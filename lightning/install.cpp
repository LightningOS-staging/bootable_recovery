// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <fcntl.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <filesystem>

#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>

#include "install/adb_install.h"
#include "install/fuse_install.h"
#include "install/install.h"
#include "otautil/package.h"
#include "otautil/sysutil.h"
#include "partitions.h"
#include "recovery_utils/roots.h"

namespace fs = std::filesystem;

namespace lightning {

namespace {

struct Entry {
  std::string path;
  std::string name;
  bool directory;
  uint64_t size;
};

std::vector<Entry> ListImages(const std::string& dir) {
  std::vector<Entry> entries;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code item;
    std::string name = it->path().filename();
    bool directory = it->is_directory(item);
    if (name[0] == '.' || (!directory && !android::base::EndsWithIgnoreCase(name, ".zip") &&
                           !android::base::EndsWithIgnoreCase(name, ".img"))) {
      continue;
    }
    uint64_t size = directory ? 0 : it->file_size(item);
    entries.push_back({ it->path(), name, directory, item ? 0 : size });
  }
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
    if (a.directory != b.directory) return a.directory;
    return a.name < b.name;
  });
  return entries;
}

struct ImageTarget {
  const char* partition;
  std::string magic;
};

bool ChecksumAccepted(App& app, const std::string& path) {
  std::string content;
  for (const char* suffix : { ".sha256", ".sha256sum" }) {
    if (android::base::ReadFileToString(path + suffix, &content)) break;
  }
  if (content.empty()) return true;
  std::string expected = content.substr(0, content.find_first_of(" \t\r\n"));
  std::transform(expected.begin(), expected.end(), expected.begin(), tolower);
  std::error_code ec;
  uint64_t size = fs::file_size(path, ec);
  std::string name = fs::path(path).filename();
  std::string actual;
  int last = -1;
  bool ok = CopyImage(path, false, "", false, nullptr, &actual, [&](uint64_t done) {
    int percent = size ? done * 100 / size : 0;
    if (percent != last) ShowWorking(app, "Checking file", name, last = percent);
    return true;
  });
  app.ResetInput();
  if (ok && actual == expected) return true;
  app.Message(Shape::kTriangle, kWipe, Icon::kWarning, "File is damaged",
              name + " does not match its SHA-256 file. Nothing was installed.");
  return false;
}

void FlashImage(App& app, const Entry& image) {
  if (!app.trusted) {
    app.Message(Shape::kTriangle, kWipe, Icon::kWarning, "Bootloader locked",
                "Unlock the bootloader to flash images.");
    return;
  }
  const ImageTarget targets[] = {
    { "boot", "ANDROID!" },     { "init_boot", "ANDROID!" },        { "recovery", "ANDROID!" },
    { "vendor_boot", "VNDRBOOT" }, { "vendor_kernel_boot", "VNDRBOOT" },
    { "dtbo", "\xd7\xb7\xab\x1e" }, { "vbmeta", "AVB0" },
    { "vbmeta_system", "AVB0" },    { "vbmeta_vendor", "AVB0" },
  };
  std::string magic(8, '\0');
  android::base::unique_fd fd(open(image.path.c_str(), O_RDONLY | O_CLOEXEC));
  if (fd == -1 || !android::base::ReadFully(fd, magic.data(), magic.size())) magic.clear();

  std::optional<std::string> chosen;
  app.Show([&](Frame& frame) {
    frame.Header(kMount, "Flash image", image.name, Icon::kAlbum, Shape::kScallop);
    std::vector<Item> items;
    for (const auto& target : targets) {
      if (!android::base::StartsWith(magic, target.magic)) continue;
      auto device = PartitionDevice(target.partition);
      if (!device || DeviceSize(*device) < image.size) continue;
      items.push_back({ Icon::kMemory, DeviceLabel(*device),
                        HumanSize(DeviceSize(*device)), [&, name = std::string(target.partition)] {
                          chosen = name;
                          app.Back();
                        } });
    }
    if (items.empty()) {
      frame.Empty("This file is not a boot, dtbo or vbmeta image that fits this phone.");
    } else {
      frame.Label("Choose the partition");
      frame.List(kMount, items);
      frame.Note("A wrong image can stop the phone from starting. Keep a backup of the partition.");
      frame.Dock(kMount, { { "Back up first", [&] { BackupPage(app); } } });
    }
  });
  if (!chosen || app.Leaving()) return;
  auto device = PartitionDevice(*chosen);
  if (!device) return;
  if (!ChecksumAccepted(app, image.path)) return;
  if (!app.Confirm("Flash " + DeviceLabel(*device) + "?",
                   image.name + " replaces this partition. A wrong image can stop the phone from starting.",
                   "Hold to flash", Icon::kAlbum, kMount, Shape::kScallop)) {
    return;
  }
  int last = -1;
  std::string error;
  bool ok = WritePartition(image.path, false, *device, "", [&](uint64_t done) {
    int percent = image.size ? done * 100 / image.size : 0;
    if (percent != last) ShowWorking(app, "Flashing " + *chosen, image.name, last = percent, kMount, Shape::kScallop);
    return true;
  }, &error);
  app.ResetInput();
  app.Message(Shape::kSunny, ok ? kBackup : kWipe, ok ? Icon::kCheck : Icon::kWarning,
              ok ? "Flashed" : "Not flashed",
              ok ? image.name + " was written to " + DeviceLabel(*device) + "." : error);
}

void DrawInstalling(App& app, const std::string& name, size_t index, size_t count) {
  app.ui->SetPainter([name, index, count](const ScreenRecoveryUI::Live& live) {
    int percent = std::clamp(static_cast<int>(live.progress * 100), 0, 100);
    std::string step = count > 1 ? android::base::StringPrintf("%zu of %zu", index + 1, count) : "";
    PaintWork({ &kInstall, Shape::kSunny, "Installing", name, percent, "Writing the package", step,
                { live.log.begin(), live.log.end() } });
  });
}

bool SignatureAccepted(App& app, const std::string& path) {
  auto package = Package::CreateFilePackage(
      path, [&app](float fraction) { app.ui->SetProgress(fraction); });
  if (!package) return false;
  app.ui->SetProgressType(RecoveryUI::DETERMINATE);
  app.ui->ShowProgress(1.0, 0);
  bool verified = verify_package(package.get(), app.ui);
  app.ui->SetProgressType(RecoveryUI::EMPTY);
  return verified ||
         app.Confirm("Signature not verified",
                     "This zip is not signed with this system's key. Install it only if you trust it.",
                     "Hold to install", Icon::kGppMaybe);
}

void ShowResult(App& app, bool ok, const std::string& summary) {
  app.Show([&](Frame& frame) {
    frame.Hero(ok ? Shape::kCookie : Shape::kTriangle, ok ? kBackup : kWipe,
               ok ? Icon::kCheck : Icon::kClose, ok ? "Installed" : "Not installed", summary,
               ok ? 156 : 89);
    std::vector<Item> items;
    if (ok) {
      items.push_back({ Icon::kDeleteSweep, "Wipe cache", "Good after a big update",
                        [&] { WipePage(app); }, std::nullopt, nullptr, false, &kWipe });
    }
    items.push_back({ Icon::kDescription, "View the log", ok ? "" : "See where it stopped",
                      [&] {
                        std::string log;
                        android::base::ReadFileToString("/tmp/recovery.log", &log);
                        app.View("Install log", log);
                      },
                      std::nullopt, nullptr, false, &kTerminal });
    frame.List(kAdvanced, items);
    const Tone& tone = ok ? kBackup : kWipe;
    if (ok) {
      frame.Dock(tone, { { "Home", [&] { app.Back(); } },
                         { "Restart system", [&] { app.Leave(Device::REBOOT); }, true } });
    } else {
      frame.Dock(tone, { { "Back", [&] { app.Back(); }, true } });
    }
  });
}

InstallResult ReceiveSideload(App& app, Device::BuiltinAction* reboot_action) {
  *app.save_log = true;
  DrawInstalling(app, "Run adb sideload with the zip on the computer", 0, 1);
  InstallResult result = ApplyFromAdb(app.device, false, reboot_action);
  app.ui->SetProgressType(RecoveryUI::EMPTY);
  app.ResetInput();
  return result;
}

void Flash(App& app, std::vector<std::string>& queue, bool reboot) {
  for (const auto& path : queue) {
    if (!ChecksumAccepted(app, path)) return;
  }
  time_t start = time(nullptr);
  size_t count = queue.size();
  size_t done = 0;
  *app.save_log = true;
  for (size_t i = 0; i < count; ++i) {
    app.ui->Print("\n-- Install %s ...\n", queue[i].c_str());
    app.ui->SetProgressType(RecoveryUI::EMPTY);
    std::string name = fs::path(queue[i]).filename();
    DrawInstalling(app, name, i, count);
    InstallResult result = INSTALL_CORRUPT;
    if (!app.settings.check_signature || SignatureAccepted(app, queue[i])) {
      DrawInstalling(app, name, i, count);
      std::string error;
      if (!ReleaseSystem(&error)) app.ui->Print("%s\n", error.c_str());
      app.ui->SetSideloadAutoReboot(i + 1 == count);
      result = InstallWithFuseFromPath(queue[i], app.device);
    }
    app.ui->Print("\nInstall completed with status %d.\n", result);
    if (result == INSTALL_REBOOT_RECOVERY) {
      app.Leave(Device::REBOOT_RECOVERY);
      return;
    }
    if (result != INSTALL_SUCCESS) break;
    ++done;
    app.ResetInput();
  }
  app.ui->SetProgressType(RecoveryUI::EMPTY);
  app.ResetInput();
  queue.clear();

  bool ok = done == count;
  long seconds = time(nullptr) - start;
  std::string summary =
      ok ? android::base::StringPrintf("%zu files in %ld min %ld s", count, seconds / 60,
                                       seconds % 60)
         : android::base::StringPrintf("%zu of %zu files installed. Read the log before rebooting.",
                                       done, count);
  if (ok && reboot) return app.Leave(Device::REBOOT);
  ShowResult(app, ok, summary);
}

void Queue(App& app, std::vector<std::string>& queue) {
  bool reboot = false;
  app.Show([&](Frame& frame) {
    frame.Header(kInstall, "Ready to install",
                 android::base::StringPrintf("%zu file%s", queue.size(), queue.size() == 1 ? "" : "s"),
                 Icon::kPlaylistAddCheck, Shape::kSunny);
    frame.Label("In this order");
    std::vector<Item> items;
    for (size_t i = 0; i < queue.size(); ++i) {
      std::error_code ec;
      uint64_t size = fs::file_size(queue[i], ec);
      Item item{ Icon::kFolderZip, fs::path(queue[i]).filename(),
                 (i ? "Installs next, " : "Installs first, ") + (ec ? std::string("?") : HumanSize(size)),
                 nullptr };
      if (i) {
        item.buttons.emplace_back(Icon::kArrowUpward, [&, i] { std::swap(queue[i - 1], queue[i]); });
      }
      item.buttons.emplace_back(Icon::kClose, [&, i] {
        queue.erase(queue.begin() + i);
        if (queue.empty()) app.Back();
      });
      items.push_back(std::move(item));
    }
    frame.List(kInstall, items);
    frame.Label("Options");
    std::vector<Item> options;
    options.push_back({ Icon::kVerified, "Check signatures", "Asks before an unsigned zip",
                        [&] {
                          app.settings.check_signature = !app.settings.check_signature;
                          app.settings.Save();
                        },
                        app.settings.check_signature, nullptr, true, &kBackup });
    options.push_back({ Icon::kRestartAlt, "Restart when finished", "Only if everything installs",
                        [&] { reboot = !reboot; }, reboot, nullptr, true, &kReboot });
    frame.List(kInstall, options);
    frame.Dock(kInstall, { { "Add", [&] { app.Back(); } },
                           { "Hold to install", [&] {
                              Flash(app, queue, reboot);
                              app.Back();
                            }, true, !queue.empty(), 1200 } });
  });
}

}  // namespace

InstallResult Sideload(Device* device, Device::BuiltinAction* reboot_action, bool* save_log) {
  ScreenRecoveryUI* ui = device->GetUI()->AsScreen();
  if (!ui || !ui->IsTextVisible() || !Canvas::LoadAssets()) {
    return ApplyFromAdb(device, false, reboot_action);
  }
  App app(device, ui, save_log);
  return ReceiveSideload(app, reboot_action);
}

void SideloadPage(App& app) {
  std::string error;
  if (android::base::GetBoolProperty("ro.virtual_ab.enabled", false) && !ReleaseSystem(&error)) {
    Reboot("sideload");
    return;
  }
  Device::BuiltinAction reboot_action = Device::NO_ACTION;
  InstallResult result = ReceiveSideload(app, &reboot_action);
  if (result == INSTALL_NONE) return;
  if (result == INSTALL_REBOOT) return app.Leave(reboot_action);
  if (result == INSTALL_REBOOT_RECOVERY) return app.Leave(Device::REBOOT_RECOVERY);
  bool ok = result == INSTALL_SUCCESS;
  ShowResult(app, ok, ok ? "The package was installed." : "Read the log before rebooting.");
}

void InstallPage(App& app) {
  std::vector<std::string> queue;
  std::vector<Entry> entries;
  std::string listed;
  std::string dir;
  std::string root;
  app.Show([&](Frame& frame) {
    auto storage = app.CurrentStorage();
    if (storage && storage->path != root) {
      root = storage->path;
      dir = root;
      std::error_code ec;
      if (fs::is_directory(root + "/Download", ec)) dir += "/Download";
    }
    if (listed != dir) {
      entries = ListImages(dir);
      listed = dir;
    }
    frame.Header(kInstall, "Install", "Tap zips in the order you want them", Icon::kBolt,
                 Shape::kSunny);
    frame.Path(kInstall, root, dir, [&](const std::string& path) { dir = path; });
    std::vector<Item> items;
    for (const auto& entry : entries) {
      bool zip = android::base::EndsWithIgnoreCase(entry.name, ".zip");
      if (entry.directory) {
        items.push_back({ Icon::kFolder, entry.name, "Folder", [&, path = entry.path] { dir = path; },
                          std::nullopt, nullptr, false, &kFiles });
      } else if (zip) {
        auto at = std::find(queue.begin(), queue.end(), entry.path);
        items.push_back({ Icon::kFolderZip, entry.name, HumanSize(entry.size),
                          [&, path = entry.path] {
                            auto found = std::find(queue.begin(), queue.end(), path);
                            if (found == queue.end()) {
                              queue.push_back(path);
                            } else {
                              queue.erase(found);
                            }
                          },
                          at != queue.end() });
      } else {
        items.push_back({ Icon::kAlbum, entry.name, HumanSize(entry.size),
                          [&, entry] { FlashImage(app, entry); }, std::nullopt, nullptr, false,
                          &kMount });
      }
    }
    if (!items.empty()) frame.List(kInstall, items);
    if (std::all_of(entries.begin(), entries.end(), [](const Entry& e) { return e.directory; })) {
      frame.Empty("No zips or images in this folder. Other kinds of files are in Files.");
    }
    frame.Label("Other ways");
    std::vector<Item> other;
    other.push_back({ Icon::kCable, "Sideload from a computer", "Send a zip over USB",
                      [&] { SideloadPage(app); }, std::nullopt, nullptr, false, &kAdvanced });
    other.push_back({ Icon::kSdCard, "Storage", storage ? storage->label : "None",
                      [&] { app.PickStorage(); }, std::nullopt, nullptr, false, &kTerminal });
    if (!DataReadable()) {
      other.push_back({ DataLocked() ? Icon::kLock : Icon::kWarning, "Internal storage",
                        DataLocked() ? "Locked. Tap to unlock" : DataHint(),
                        [&] { ExplainData(app); } });
    }
    frame.List(kInstall, other);
    if (!queue.empty()) {
      frame.Dock(kInstall, { { "Clear", [&] { queue.clear(); } },
                             { android::base::StringPrintf("Review %zu file%s", queue.size(),
                                                           queue.size() == 1 ? "" : "s"),
                               [&] { Queue(app, queue); }, true } });
    }
  });
}

}  // namespace lightning

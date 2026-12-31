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
  });
  app.ResetInput();
  if (ok && actual == expected) return true;
  app.Message(Shape::kGem, kWipe, Icon::kWarning, "File is damaged",
              name + " does not match its SHA-256 file. Nothing was installed.");
  return false;
}

void FlashImage(App& app, const Entry& image) {
  if (!app.trusted) {
    app.Message(Shape::kGem, kWipe, Icon::kWarning, "Bootloader locked",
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
    frame.Header(kInstall, "Flash image", image.name, Icon::kAlbum);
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
      frame.Hero(Shape::kGem, kWipe, Icon::kWarning, "No matching partition",
                 "This file is not a boot, dtbo or vbmeta image that fits this phone.");
    } else {
      frame.Label("CHOOSE THE PARTITION");
      frame.List(kInstall, items);
    }
  });
  if (!chosen || app.Leaving()) return;
  auto device = PartitionDevice(*chosen);
  if (!device) return;
  if (!ChecksumAccepted(app, image.path)) return;
  if (!app.Confirm("Flash " + DeviceLabel(*device) + "?",
                   image.name + " replaces this partition. A wrong image can stop the phone from booting.",
                   "Hold power for 3 seconds to flash", Icon::kWarning)) {
    return;
  }
  int last = -1;
  std::string error;
  bool ok = WritePartition(image.path, false, *device, "", [&](uint64_t done) {
    int percent = image.size ? done * 100 / image.size : 0;
    if (percent != last) ShowWorking(app, "Flashing " + *chosen, image.name, last = percent);
  }, &error);
  app.ResetInput();
  app.Message(Shape::kSunny, ok ? kBackup : kWipe, ok ? Icon::kCheck : Icon::kWarning,
              ok ? "Flashed" : "Flash failed", ok ? image.name : error);
}

void DrawInstalling(App& app, const std::string& name, size_t index, size_t count) {
  app.ui->SetPainter([name, index, count](const ScreenRecoveryUI::Live& live) {
    Canvas canvas;
    float column = std::min(Canvas::Width(), 520.0f);
    float left = (Canvas::Width() - column) / 2 + 16;
    float width = column - 32;
    float cx = left + width / 2;
    int percent = std::clamp(static_cast<int>(live.progress * 100), 0, 100);
    canvas.DrawShape(Shape::kSunny, cx, 160, 220, kInstall.container);
    canvas.TextCentered(cx, 112, std::to_string(percent) + "%", 56, kText, Font::kBold);
    canvas.TextCentered(cx, 190,
                        android::base::StringPrintf("%zu of %zu", index + 1, count), 13, kDim);
    canvas.TextCentered(cx, 288, Canvas::Fit(name, width, 20, Font::kBold), 20, kText, Font::kBold);
    canvas.Round({ left, 336, width, 6 }, 3, kHigh);
    float filled = width * percent / 100;
    float phase = std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch() %
                                               std::chrono::seconds(1))
                      .count() *
                  2 * static_cast<float>(M_PI);
    float column_width = 2 / Canvas::Unit();
    for (float x = 0; x < filled; x += column_width) {
      canvas.Fill({ left + x, 336 + 4 * sinf(x / 5.1f - phase), column_width, 6 }, kInstall.accent);
    }
    float top = 364;
    float height = std::max(120.0f, Canvas::Height() - top - 16);
    canvas.Round({ left, top, width, height }, 24, kBlack);
    size_t rows = (height - 32) / 18;
    size_t first = live.log.size() > rows ? live.log.size() - rows : 0;
    float y = top + 16;
    for (size_t i = first; i < live.log.size(); ++i) {
      size_t fit = std::max(1.0f, (width - 32) / Canvas::Measure("m", 11, Font::kMono));
      canvas.Text(left + 16, y, live.log[i].substr(0, fit), 11, Rgb(0x9fe0a8), Font::kMono);
      y += 18;
    }
    Canvas::Clear(kBackground);
    canvas.Replay(0);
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
                     "This zip is not signed with this ROM's key. Install it only if you trust it.",
                     "Hold power for 3 seconds to install", Icon::kWarning);
}

void ShowResult(App& app, bool ok, const std::string& summary) {
  app.Show([&](Frame& frame) {
    frame.y = 80;
    frame.Hero(Shape::kSunny, ok ? kBackup : kWipe, ok ? Icon::kCheck : Icon::kWarning,
               ok ? "Installed" : "Install failed", summary);
    frame.Bottom(300);
    frame.Button("Reboot system", Icon::kRestartAlt, kBackup.accent, kBackup.on_accent,
                 [&] { app.Leave(Device::REBOOT); });
    std::vector<Item> items;
    items.push_back({ Icon::kDeleteSweep, "Wipe cache and Dalvik", "", [&] { WipePage(app); } });
    items.push_back({ Icon::kDescription, "View install log", "", [&] {
                       std::string log;
                       android::base::ReadFileToString("/tmp/recovery.log", &log);
                       app.View("Install log", log);
                     } });
    items.push_back({ Icon::kHome, "Back to home", "", [&] { app.Back(); } });
    frame.List(kAdvanced, items);
  });
}

InstallResult ReceiveSideload(App& app, Device::BuiltinAction* reboot_action) {
  *app.save_log = true;
  DrawInstalling(app, "ADB sideload", 0, 1);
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
    frame.Header(kInstall, "Ready to flash",
                 android::base::StringPrintf("%zu files, flashed in this order", queue.size()),
                 Icon::kPlaylistAddCheck);
    std::vector<Item> items;
    for (size_t i = 0; i < queue.size(); ++i) {
      std::error_code ec;
      uint64_t size = fs::file_size(queue[i], ec);
      items.push_back({ Icon::kFolderZip, fs::path(queue[i]).filename(),
                        (ec ? std::string("?") : HumanSize(size)) + " - tap to remove",
                        [&, i] {
                          queue.erase(queue.begin() + i);
                          if (queue.empty()) app.Back();
                        },
                        std::nullopt, std::to_string(i + 1) });
    }
    frame.List(kInstall, items);
    std::vector<Item> options;
    options.push_back({ Icon::kVerified, "Check zip signature", "",
                        [&] {
                          app.settings.check_signature = !app.settings.check_signature;
                          app.settings.Save();
                        },
                        app.settings.check_signature });
    options.push_back({ Icon::kRestartAlt, "Reboot when finished", "Only if every zip installs",
                        [&] { reboot = !reboot; }, reboot });
    options.push_back({ Icon::kAdd, "Add another file", "", [&] { app.Back(); } });
    frame.List(kInstall, options);
    frame.Bottom(74);
    frame.Button("Swipe or press power to flash", Icon::kBolt, kInstall.accent, kInstall.on_accent,
                 [&] {
                   Flash(app, queue, reboot);
                   app.Back();
                 },
                 true);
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
    frame.Header(kInstall, "Install",
                 storage ? storage->label + dir.substr(root.size()) : "No storage",
                 Icon::kSystemUpdateAlt);
    std::vector<Item> items;
    items.push_back({ Icon::kSdCard, "Storage", storage ? storage->label : "",
                      [&] { app.PickStorage(); } });
    if (dir != root) {
      items.push_back({ Icon::kFolderOpen, "Up one folder", "",
                        [&] { dir = fs::path(dir).parent_path(); } });
    }
    bool found = false;
    for (const auto& entry : ListImages(dir)) {
      found |= !entry.directory;
      bool zip = android::base::EndsWithIgnoreCase(entry.name, ".zip");
      items.push_back({ entry.directory ? Icon::kFolder : zip ? Icon::kFolderZip : Icon::kAlbum,
                        entry.name, entry.directory ? "Folder" : HumanSize(entry.size),
                        [&, entry, zip] {
                          if (entry.directory) {
                            dir = entry.path;
                          } else if (zip) {
                            if (std::find(queue.begin(), queue.end(), entry.path) == queue.end()) {
                              queue.push_back(entry.path);
                            }
                            Queue(app, queue);
                          } else {
                            FlashImage(app, entry);
                          }
                        } });
    }
    frame.List(kInstall, items);
    std::string hint = found ? "" : "No zip or img files in this folder. Other files are in Files.\n";
    for (const auto& line : Canvas::Wrap(hint + DataHint(), frame.width - 16, 13)) {
      frame.canvas.Text(frame.left + 8, frame.y, line, 13, kDim);
      frame.y += 20;
    }
    std::vector<Item> other;
    other.push_back({ Icon::kCable, "ADB sideload", "Send a zip from your computer",
                      [&] { SideloadPage(app); } });
    frame.List(kInstall, other);
    if (!queue.empty()) {
      frame.Bottom(74);
      frame.Button("Review queue", Icon::kPlaylistAddCheck, kInstall.accent, kInstall.on_accent,
                   [&] { Queue(app, queue); });
    }
  });
}

}  // namespace lightning

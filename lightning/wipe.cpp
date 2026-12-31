// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <unistd.h>

#include <algorithm>
#include <filesystem>

#include <android-base/file.h>
#include <android-base/strings.h>
#include <fs_mgr/roots.h>
#include <fstab/fstab.h>

#include "install/wipe_data.h"
#include "partitions.h"
#include "recovery_utils/roots.h"

namespace lightning {

namespace {

bool Formattable(const std::string& mount_point) {
  Volume* volume = volume_for_mount_point(mount_point);
  return volume && (volume->fs_type == "ext4" || volume->fs_type == "f2fs");
}

bool WipeDalvik() {
  std::error_code ec;
  std::filesystem::remove_all("/data/dalvik-cache", ec);
  return !ec;
}

void ShowBusy(App& app) {
  std::vector<Hit> hits;
  Canvas canvas;
  Frame frame(app, canvas, hits);
  frame.y = 120;
  frame.Hero(Shape::kSunny, kWipe, Icon::kDeleteSweep, "Wiping", "Do not power off the phone.");
  app.Present(std::move(canvas), 0);
}

bool TypedYes(App& app, const std::string& title) {
  auto text = app.Prompt(title, "");
  return text && android::base::EqualsIgnoreCase(android::base::Trim(*text), "yes");
}

void FormatData(App& app, const std::string& type) {
  if (!TypedYes(app, "Type yes to format data") ||
      !app.Confirm("Format data?",
                   "This erases every app, photo and file in internal storage. It cannot be undone.",
                   "Hold power for 3 seconds to format", Icon::kDeleteForever)) {
    return;
  }
  *app.save_log = true;
  ShowBusy(app);
  bool ok = WipeData(app.device, false, type);
  app.ResetInput();
  std::string hint = DataHint();
  app.Message(Shape::kSunny, ok ? kBackup : kWipe, ok ? Icon::kCheck : Icon::kWarning,
              ok ? "Formatted" : "Format failed",
              !ok ? "See the recovery log for details."
                  : hint.empty() ? "Internal storage was formatted." : hint);
}

struct Mounted {
  std::string device;
  std::string type;
};

std::optional<Mounted> FindMount(const std::string& point) {
  std::string mounts;
  std::optional<Mounted> found;
  android::base::ReadFileToString("/proc/self/mounts", &mounts);
  for (const auto& line : android::base::Split(mounts, "\n")) {
    auto fields = android::base::Split(line, " ");
    if (fields.size() > 3 && fields[1] == point) found = Mounted{ fields[0], fields[2] };
  }
  return found;
}

void CheckFileSystem(App& app, const std::string& point, bool resize) {
  Volume* volume = volume_for_mount_point(point);
  if (!volume) return;
  auto mounted = FindMount(point);
  Mounted target = mounted.value_or(Mounted{ volume->blk_device, volume->fs_type });
  if (!app.Confirm(resize ? "Resize file system?" : "Repair file system?",
                   point + " is unmounted and checked. Damaged files may be removed. Back up first.",
                   resize ? "Hold power for 3 seconds to resize"
                          : "Hold power for 3 seconds to repair",
                   Icon::kHealing)) {
    return;
  }
  *app.save_log = true;
  if (!Unmount(target.device)) {
    app.ResetInput();
    app.Message(Shape::kGem, kWipe, Icon::kWarning, "Storage is busy",
                "Reboot recovery and try again before opening any files.");
    return;
  }
  ShowWorking(app, resize ? "Resizing" : "Repairing", point, -1);
  std::string log;
  int result;
  if (target.type == "f2fs") {
    result = Execute({ "fsck.f2fs", "-f", target.device }, &log);
    if (result == 1) result = 0;
  } else {
    result = Execute({ "e2fsck", "-f", "-y", target.device }, &log);
    if (result == 1 || result == 2) result = 0;
    if (result == 0 && resize) result = Execute({ "resize2fs", target.device }, &log);
  }
  sync();
  app.ui->Print("\n%s\n", log.c_str());
  app.ResetInput();
  app.View(result == 0 ? (resize ? "Resized" : "Repaired") : "Not finished", log);
}

void FileSystemPage(App& app) {
  std::vector<std::string> types;
  android::fs_mgr::Fstab table;
  if (android::fs_mgr::ReadDefaultFstab(&table)) {
    for (const auto& entry : table) {
      if (entry.mount_point == "/data" && (entry.fs_type == "ext4" || entry.fs_type == "f2fs") &&
          std::find(types.begin(), types.end(), entry.fs_type) == types.end()) {
        types.push_back(entry.fs_type);
      }
    }
  }
  app.Show([&](Frame& frame) {
    frame.Header(kWipe, "File systems", "Repair, resize or change", Icon::kHealing);
    std::vector<Item> items;
    for (const std::string point : { "/data", "/cache" }) {
      Volume* volume = volume_for_mount_point(point);
      if (!volume || !Formattable(point)) continue;
      auto mounted = FindMount(point);
      if (point == "/data" && !volume->metadata_key_dir.empty() && (!mounted || DataReadOnly())) {
        items.push_back({ Icon::kWarning, "Data", "Unlock and allow changes first", nullptr });
        continue;
      }
      std::string type = mounted ? mounted->type : volume->fs_type;
      items.push_back({ Icon::kHealing, "Repair " + point.substr(1), type,
                        [&app, point] { CheckFileSystem(app, point, false); } });
      if (type == "ext4") {
        items.push_back({ Icon::kHardDrive, "Resize " + point.substr(1), "Fill the whole partition",
                          [&app, point] { CheckFileSystem(app, point, true); } });
      }
    }
    if (types.size() > 1) {
      for (const auto& type : types) {
        items.push_back({ Icon::kSwapHoriz, "Format data as " + type, "Erases everything",
                          [&app, type] { FormatData(app, type); } });
      }
    }
    if (items.empty()) {
      frame.Label("NOTHING TO REPAIR ON THIS PHONE");
    } else {
      frame.List(kWipe, items);
    }
  });
}

void Done(App& app, bool ok, const std::string& what) {
  app.ResetInput();
  app.Message(Shape::kSunny, ok ? kBackup : kWipe, ok ? Icon::kCheck : Icon::kWarning,
              ok ? "Wiped" : "Wipe failed", ok ? what : "See the recovery log for details.");
}

}  // namespace

void WipePage(App& app) {
  bool dalvik = false;
  bool cache = false;
  bool system = false;
  bool vendor = false;
  app.Show([&](Frame& frame) {
    frame.Header(kWipe, "Wipe", "Pick what to erase", Icon::kDeleteSweep);
    std::vector<Item> items;
    if (DataReadable() && !DataReadOnly()) {
      items.push_back({ Icon::kMemory, "Dalvik / ART cache", "Rebuilt on next boot",
                        [&] { dalvik = !dalvik; }, dalvik });
    }
    if (volume_for_mount_point("/cache")) {
      items.push_back({ Icon::kCached, "Cache", "Temporary files", [&] { cache = !cache; }, cache });
    }
    if (app.trusted && Formattable(android::fs_mgr::GetSystemRoot())) {
      items.push_back(
          { Icon::kAndroid, "System", "Removes the ROM", [&] { system = !system; }, system });
    }
    if (app.trusted && Formattable("/vendor")) {
      items.push_back({ Icon::kInventory2, "Vendor", "Removes vendor files",
                        [&] { vendor = !vendor; }, vendor });
    }
    items.push_back({ Icon::kWarning, "Format data", "Erases everything, removes encryption",
                      [&] { FormatData(app, ""); } });
    if (app.trusted) {
      items.push_back({ Icon::kHealing, "File systems", "Repair, resize or change",
                        [&] { FileSystemPage(app); } });
    }
    frame.List(kWipe, items);
    frame.Bottom(74);
    frame.Button("Wipe selected", Icon::kDelete, kWipe.accent, kWipe.on_accent, [&] {
      if (!dalvik && !cache && !system && !vendor) return;
      if ((system || vendor) &&
          !app.Confirm("Wipe system partitions?",
                       "The phone will not boot until you install a ROM again.",
                       "Hold power for 3 seconds to wipe", Icon::kDeleteForever)) {
        return;
      }
      *app.save_log = true;
      ShowBusy(app);
      bool ok = true;
      if (dalvik) ok &= WipeDalvik();
      if (cache) ok &= WipeCache(app.ui, nullptr);
      if (system) ok &= WipeSystem(app.ui, nullptr);
      if (vendor) ok &= WipePartition(app.ui, "/vendor");
      dalvik = cache = system = vendor = false;
      Done(app, ok, "The selected items were erased.");
    });
  });
}

}  // namespace lightning

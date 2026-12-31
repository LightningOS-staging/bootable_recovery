// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"
#include "decrypt.h"

#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <android-base/file.h>
#include <android-base/strings.h>
#include <fs_mgr/roots.h>
#include <volume_manager/VolumeManager.h>

#include "install/snapshot_utils.h"
#include "recovery_utils/roots.h"

using android::volmgr::VolumeInfo;
using android::volmgr::VolumeManager;

namespace lightning {

namespace {

bool Mounted(const std::string& point) {
  std::string mounts;
  android::base::ReadFileToString("/proc/self/mounts", &mounts);
  return mounts.find(" " + point + " ") != std::string::npos;
}

bool Toggle(const std::string& volume, const std::string& point) {
  if (Mounted(point)) return umount(point.c_str()) == 0;
  if (point == "/mnt/system" || point == "/mnt/vendor") {
    if (!logical_partitions_mapped() && !CreateSnapshotPartitions()) return false;
    map_logical_partitions();
  }
  mkdir(point.c_str(), 0755);
  return ensure_path_mounted_at(volume, point) == 0;
}

}  // namespace

void MountPage(App& app) {
  app.Show([&](Frame& frame) {
    frame.Header(kMount, "Mount", "What this phone can reach", Icon::kHardDrive, Shape::kScallop);
    frame.Label("Internal storage");
    std::vector<Item> data;
    if (DataReadable() && CanAllowChanges()) {
      bool allowed = !DataReadOnly();
      data.push_back({ Icon::kEdit, "Allow changes",
                       allowed ? "Files can be edited and deleted" : "Read only until you turn this on",
                       [&app, allowed] {
                         std::string error = AllowChanges(!allowed);
                         app.ResetInput();
                         if (!error.empty()) {
                           app.Message(Shape::kTriangle, kWipe, Icon::kWarning, "Not changed", error);
                         }
                       },
                       allowed, nullptr, true, &kWipe });
    } else if (DataReadable()) {
      data.push_back({ Icon::kSmartphone, "Data", DataReadOnly() ? "Read only" : "Mounted", nullptr });
    } else {
      data.push_back({ DataLocked() ? Icon::kLockOpen : Icon::kWarning,
                       DataLocked() ? "Unlock storage" : "Internal storage",
                       DataLocked() ? "Asks for your screen lock" : DataHint(),
                       [&app] { ExplainData(app); }, std::nullopt, nullptr, false, &kInstall });
    }
    frame.List(kMount, data);

    struct Partition {
      Icon icon;
      const char* title;
      std::string volume;
      std::string point;
    };
    const Partition partitions[] = {
      { Icon::kAndroid, "System", android::fs_mgr::GetSystemRoot(), "/mnt/system" },
      { Icon::kInventory2, "Vendor", "/vendor", "/mnt/vendor" },
      { Icon::kCached, "Cache", "/cache", "/cache" },
    };
    frame.Label("Partitions");
    std::vector<Item> items;
    for (const auto& partition : partitions) {
      if (!volume_for_mount_point(partition.volume)) continue;
      bool mounted = Mounted(partition.point);
      items.push_back({ partition.icon, partition.title,
                        mounted ? "Mounted at " + partition.point : "Not mounted",
                        [&app, volume = partition.volume, point = partition.point] {
                          if (!Toggle(volume, point)) {
                            app.Message(Shape::kTriangle, kWipe, Icon::kWarning, "Mount failed", point);
                          }
                        },
                        mounted, nullptr, true });
    }
    frame.List(kMount, items);

    std::vector<Item> drives;
    std::vector<VolumeInfo> volumes;
    VolumeManager::Instance()->getVolumeInfo(volumes);
    for (const auto& volume : volumes) {
      if (!volume.mMountable) continue;
      bool mounted = Mounted(volume.mPath);
      drives.push_back({ Icon::kUsb, volume.mLabel,
                         mounted ? "Turn off before you unplug it" : "Safe to remove",
                         [&app, id = volume.mId, mounted] {
                           if (!SetDrive(id, !mounted)) app.Toast("The drive is busy");
                         },
                         mounted, nullptr, true, &kBackup });
    }
    if (!drives.empty()) {
      frame.Label("Drives");
      frame.List(kMount, drives);
    }
  });
}

}  // namespace lightning

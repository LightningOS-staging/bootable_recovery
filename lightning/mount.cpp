// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"
#include "decrypt.h"

#include <sys/mount.h>
#include <sys/stat.h>

#include <android-base/file.h>
#include <android-base/strings.h>
#include <fs_mgr/roots.h>

#include "install/snapshot_utils.h"
#include "recovery_utils/roots.h"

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
    frame.Header(kMount, "Mount", "Partitions and storage", Icon::kHardDrive);
    struct Partition {
      Icon icon;
      const char* title;
      std::string volume;
      std::string point;
    };
    const Partition partitions[] = {
      { Icon::kHardDrive, "Data", "/data", "/data" },
      { Icon::kAndroid, "System", android::fs_mgr::GetSystemRoot(), "/mnt/system" },
      { Icon::kInventory2, "Vendor", "/vendor", "/mnt/vendor" },
      { Icon::kCached, "Cache", "/cache", "/cache" },
    };
    std::vector<Item> items;
    for (const auto& partition : partitions) {
      if (!volume_for_mount_point(partition.volume)) continue;
      bool mounted = Mounted(partition.point);
      std::string state = mounted ? "Mounted at " + partition.point : "Not mounted";
      if (mounted && partition.point == "/data") state = DataState();
      items.push_back({ partition.icon, partition.title, state,
                        [&app, volume = partition.volume, point = partition.point] {
                          if (point == "/data" && !Mounted(point) &&
                              !volume_for_mount_point(point)->metadata_key_dir.empty()) {
                            ExplainData(app);
                          } else if (!Toggle(volume, point)) {
                            app.Message(Shape::kGem, kWipe, Icon::kWarning, "Mount failed", point);
                          }
                        },
                        mounted });
    }
    frame.List(kMount, items);
    auto storage = app.CurrentStorage();
    std::vector<Item> options;
    options.push_back({ Icon::kSdCard, "Select storage", storage ? storage->label : "None",
                        [&] { app.PickStorage(); } });
    if (DataReadable() && CanAllowChanges()) {
      bool allowed = !DataReadOnly();
      options.push_back({ Icon::kWarning, "Allow changes",
                          allowed ? "Internal storage can be edited" : "Internal storage is read only",
                          [&app, allowed] {
                            std::string error = AllowChanges(!allowed);
                            app.ResetInput();
                            if (!error.empty()) {
                              app.Message(Shape::kGem, kWipe, Icon::kWarning, "Not changed", error);
                            }
                          },
                          allowed });
    }
    frame.List(kMount, options);
  });
}

}  // namespace lightning

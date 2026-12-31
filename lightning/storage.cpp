// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"
#include "decrypt.h"

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <cerrno>
#include <set>

#include <android-base/file.h>
#include <android-base/stringprintf.h>
#include <volume_manager/VolumeManager.h>

#include "recovery_utils/roots.h"

using android::volmgr::VolumeInfo;
using android::volmgr::VolumeManager;

namespace lightning {

namespace {

enum class Data { kReadable, kEmpty, kEncrypted, kUnavailable };

std::optional<Data> g_data;
std::optional<std::vector<Storage>> g_storages;
std::set<std::string> g_ejected;

Data ProbeData() {
  auto volume = volume_for_mount_point("/data");
  if (!volume) return Data::kUnavailable;
  const std::string& keys = volume->metadata_key_dir;
  if (!keys.empty() && !MountedAt("/data")) {
    if (ensure_path_mounted(keys) != 0) return Data::kUnavailable;
    if (access((keys + "/key").c_str(), F_OK) == 0) return Data::kEncrypted;
    return errno == ENOENT ? Data::kEmpty : Data::kUnavailable;
  }
  if (ensure_path_mounted("/data") != 0) return Data::kUnavailable;
  for (const char* dir : { "/data/media/0/Android", "/data/media/0/Download",
                           "/data/media/0/DCIM" }) {
    if (access(dir, F_OK) == 0) return Data::kReadable;
  }
  return access("/data/misc/vold/user_keys", F_OK) == 0 ? Data::kEncrypted : Data::kEmpty;
}

Data State() {
  if (!g_data) g_data = ProbeData();
  return *g_data;
}

}  // namespace

bool MountedAt(const std::string& point) {
  std::string mounts;
  android::base::ReadFileToString("/proc/self/mounts", &mounts);
  return mounts.find(" " + point + " ") != std::string::npos;
}

bool DataReadOnly() {
  struct statvfs data;
  return MountedAt("/data") && statvfs("/data", &data) == 0 && (data.f_flag & ST_RDONLY);
}

void ForgetStorage() {
  g_data.reset();
  g_storages.reset();
}

bool DataReadable() {
  return State() == Data::kReadable;
}

bool DataLocked() {
  return State() == Data::kEncrypted;
}

std::string DataState() {
  switch (State()) {
    case Data::kReadable:
      return "data readable";
    case Data::kEmpty:
      return "data empty";
    case Data::kEncrypted:
      return "data encrypted";
    case Data::kUnavailable:
      return "data unavailable";
  }
}

std::string DataHint() {
  std::string reason;
  switch (State()) {
    case Data::kReadable:
      return "";
    case Data::kEmpty:
      reason = "Internal storage is empty until Android starts once.";
      break;
    case Data::kEncrypted:
      reason = DecryptSupported()
                   ? "Internal storage is locked. Unlock it from the home screen."
                   : "Recovery cannot unlock encrypted storage on this device.";
      break;
    case Data::kUnavailable:
      reason = "Recovery could not read internal storage.";
      break;
  }
  return reason + " Use ADB sideload or a USB drive.";
}

void ExplainData(App& app) {
  if (DecryptSupported() && State() == Data::kEncrypted) return UnlockData(app);
  std::string state = DataState();
  state[0] = 'D';
  app.Message(Shape::kSunny, kInstall, Icon::kWarning, state, DataHint());
}

std::vector<Storage> Storages() {
  if (g_storages) return *g_storages;
  std::vector<Storage> storages;
  if (DataReadable()) {
    bool read_only = DataReadOnly();
    storages.push_back({ read_only ? "Internal storage, read only" : "Internal storage",
                         "/data/media/0", !read_only });
  }
  std::vector<VolumeInfo> volumes;
  VolumeManager::Instance()->getVolumeInfo(volumes);
  for (const auto& volume : volumes) {
    if (volume.mMountable &&
        (MountedAt(volume.mPath) || (!g_ejected.count(volume.mId) &&
                                     VolumeManager::Instance()->volumeMount(volume.mId)))) {
      storages.push_back({ volume.mLabel, volume.mPath, true });
    }
  }
  storages.push_back({ "Temporary, lost on restart", "/tmp", false });
  g_storages = storages;
  return storages;
}

bool SetDrive(const std::string& id, bool mounted) {
  sync();
  bool ok = mounted ? VolumeManager::Instance()->volumeMount(id)
                    : VolumeManager::Instance()->volumeUnmount(id);
  if (ok && !mounted) g_ejected.insert(id);
  if (mounted) g_ejected.erase(id);
  ForgetStorage();
  return ok;
}

std::string HumanSize(uint64_t bytes) {
  if (bytes >= 1ULL << 30) return android::base::StringPrintf("%.1f GB", bytes / 1073741824.0);
  if (bytes >= 1ULL << 20) return android::base::StringPrintf("%.1f MB", bytes / 1048576.0);
  return android::base::StringPrintf("%.0f KB", bytes / 1024.0);
}

void OwnByMedia(const std::string& path) {
  if (path.rfind("/data/media/", 0) != 0) return;
  struct stat info;
  if (lstat(path.c_str(), &info) != 0) return;
  lchown(path.c_str(), 1023, 1023);
  if (!S_ISLNK(info.st_mode)) chmod(path.c_str(), S_ISDIR(info.st_mode) ? 0775 : 0664);
}

}  // namespace lightning

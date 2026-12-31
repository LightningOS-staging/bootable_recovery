// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "partitions.h"

#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <vector>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
#include <openssl/sha.h>

#include "decrypt.h"
#include "recovery_utils/roots.h"

namespace lightning {

std::string SlotSuffix() {
  return android::base::GetProperty("ro.boot.slot_suffix", "");
}

static bool NoPendingUpdate(std::string* error) {
  if (android::base::GetBoolProperty("ro.virtual_ab.enabled", false)) {
    if (ensure_path_mounted("/metadata") != 0) {
      *error = "Cannot read the update state on /metadata.";
      return false;
    }
    std::error_code ec;
    bool pending = std::filesystem::exists("/metadata/ota/snapshots", ec) &&
                   !std::filesystem::is_empty("/metadata/ota/snapshots", ec);
    if (pending || ec) {
      *error = "A system update is pending. Boot Android once before doing this.";
      return false;
    }
  }
  return true;
}

bool MapLogical(std::string* error) {
  if (!android::base::GetBoolProperty("ro.boot.dynamic_partitions", false)) return true;
  if (!NoPendingUpdate(error)) return false;
  if (!logical_partitions_mapped()) map_logical_partitions();
  usleep(500 * 1000);
  return true;
}

static bool UnmountSystem() {
  std::string mounts;
  if (!android::base::ReadFileToString("/proc/self/mounts", &mounts)) return false;
  auto lines = android::base::Split(mounts, "\n");
  bool ok = true;
  for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
    auto fields = android::base::Split(*line, " ");
    if (fields.size() < 2 || fields[1] == "/data" ||
        !android::base::StartsWith(fields[0], "/dev/block/")) {
      continue;
    }
    std::error_code ec;
    std::string device = std::filesystem::canonical(fields[0], ec);
    if (!android::base::StartsWith(device, "/dev/block/dm-")) continue;
    if (umount(fields[1].c_str()) != 0) {
      PLOG(WARNING) << "Failed to unmount " << fields[1];
      ok = false;
    }
  }
  return ok;
}

bool ReleaseSystem(std::string* error) {
  if (!logical_partitions_mapped()) return true;
  if (!NoPendingUpdate(error)) return false;
  ReleaseKeyServices();
  for (int i = 0; i < 50; ++i) {
    if (UnmountSystem() && unmap_logical_partitions()) return true;
    usleep(100 * 1000);
  }
  *error = "The system partitions are in use. Reboot recovery and try again.";
  return false;
}

std::optional<std::string> PartitionDevice(const std::string& name) {
  std::string suffix = SlotSuffix();
  std::vector<std::string> names{ name + suffix };
  if (!suffix.empty()) names.push_back(name);
  for (const auto& candidate : names) {
    for (const std::string dir : { "/dev/block/by-name/", "/dev/block/bootdevice/by-name/",
                                   "/dev/block/mapper/" }) {
      struct stat info;
      std::string path = dir + candidate;
      if (stat(path.c_str(), &info) == 0 && S_ISBLK(info.st_mode)) return path;
    }
  }
  return std::nullopt;
}

std::string DeviceLabel(const std::string& device) {
  return std::filesystem::path(device).filename();
}

uint64_t DeviceSize(const std::string& path) {
  android::base::unique_fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
  uint64_t size = 0;
  if (fd == -1 || ioctl(fd, BLKGETSIZE64, &size) != 0) return 0;
  return size;
}

bool CopyImage(const std::string& source, bool source_gzip, const std::string& target,
               bool target_gzip, uint64_t* bytes, std::string* sha256, const Progress& progress) {
  gzFile in = nullptr;
  gzFile zipped = nullptr;
  android::base::unique_fd plain;
  android::base::unique_fd input(open(source.c_str(), O_RDONLY | O_CLOEXEC));
  if (input == -1) return false;
  if (source_gzip) {
    in = gzdopen(input.release(), "rb");
    if (!in) return false;
  }
  if (!target.empty()) {
    plain.reset(open(target.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600));
    if (plain == -1) {
      if (in) gzclose(in);
      return false;
    }
    if (target_gzip) {
      zipped = gzdopen(plain.release(), "wb1");
      if (!zipped) {
        if (in) gzclose(in);
        return false;
      }
    }
  }

  SHA256_CTX sha;
  SHA256_Init(&sha);
  std::vector<uint8_t> buffer(1 << 20);
  uint64_t total = 0;
  bool ok = true;
  while (ok) {
    ssize_t n = in ? gzread(in, buffer.data(), buffer.size())
                   : TEMP_FAILURE_RETRY(read(input, buffer.data(), buffer.size()));
    if (n < 0) ok = false;
    if (n <= 0) break;
    SHA256_Update(&sha, buffer.data(), n);
    if (zipped) {
      ok = gzwrite(zipped, buffer.data(), n) == n;
    } else if (plain != -1) {
      ok = android::base::WriteFully(plain, buffer.data(), n);
    }
    total += n;
    if (progress && !progress(total)) ok = false;
  }

  if (in && gzclose(in) != Z_OK) ok = false;
  if (zipped) {
    if (gzclose(zipped) != Z_OK) ok = false;
  } else if (plain != -1 && fsync(plain) != 0) {
    ok = false;
  }
  if (zipped) sync();

  uint8_t digest[SHA256_DIGEST_LENGTH];
  SHA256_Final(digest, &sha);
  if (sha256) {
    sha256->clear();
    for (uint8_t byte : digest) android::base::StringAppendF(sha256, "%02x", byte);
  }
  if (bytes) *bytes = total;
  return ok;
}

bool Unmount(const std::string& device) {
  struct stat target;
  std::string mounts;
  if (stat(device.c_str(), &target) != 0 ||
      !android::base::ReadFileToString("/proc/self/mounts", &mounts)) {
    return false;
  }
  for (const auto& line : android::base::Split(mounts, "\n")) {
    auto fields = android::base::Split(line, " ");
    struct stat source;
    if (fields.size() < 2 || stat(fields[0].c_str(), &source) != 0) continue;
    if (S_ISBLK(source.st_mode) && source.st_rdev == target.st_rdev &&
        umount(fields[1].c_str()) != 0) {
      return false;
    }
  }
  return true;
}

bool WritePartition(const std::string& image, bool gzip, const std::string& device,
                    const std::string& sha256, const Progress& progress, std::string* error) {
  uint64_t size = DeviceSize(device);
  if (!size || !Unmount(device)) {
    *error = "Partition is busy or unreadable: " + device;
    return false;
  }
  {
    android::base::unique_fd fd(open(device.c_str(), O_RDONLY | O_CLOEXEC));
    int writable = 0;
    if (fd == -1 || ioctl(fd, BLKROSET, &writable) != 0) {
      *error = "Cannot make the partition writable: " + device;
      return false;
    }
  }
  uint64_t bytes = 0;
  std::string written;
  if (!CopyImage(image, gzip, device, false, &bytes, &written, progress) || bytes > size ||
      (!sha256.empty() && written != sha256)) {
    *error = "Writing failed. Do not reboot, write " + device + " again.";
    return false;
  }
  return true;
}

int Execute(const std::vector<std::string>& args, std::string* output) {
  int pipes[2];
  if (pipe2(pipes, O_CLOEXEC) != 0) return -1;
  std::vector<char*> argv;
  for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
  argv.push_back(nullptr);
  pid_t child = fork();
  if (child == 0) {
    int null = open("/dev/null", O_RDONLY);
    dup2(null, STDIN_FILENO);
    dup2(pipes[1], STDOUT_FILENO);
    dup2(pipes[1], STDERR_FILENO);
    execvp(argv[0], argv.data());
    _exit(127);
  }
  android::base::unique_fd in(pipes[0]);
  close(pipes[1]);
  if (child < 0) return -1;
  char buffer[4096];
  ssize_t n;
  while ((n = TEMP_FAILURE_RETRY(read(in, buffer, sizeof(buffer)))) > 0) {
    output->append(buffer, n);
    if (output->size() > (1 << 20)) output->erase(0, output->size() - (1 << 19));
  }
  int status;
  if (TEMP_FAILURE_RETRY(waitpid(child, &status, 0)) != child || !WIFEXITED(status)) return -1;
  return WEXITSTATUS(status);
}

void OwnTree(const std::string& path) {
  OwnByMedia(path);
  std::error_code ec;
  if (!std::filesystem::is_directory(std::filesystem::symlink_status(path, ec))) return;
  for (std::filesystem::recursive_directory_iterator it(path, ec), end; !ec && it != end;
       it.increment(ec)) {
    OwnByMedia(it->path());
  }
}

void ShowWorking(App& app, const std::string& title, const std::string& detail, int percent,
                 const Tone& tone, Shape shape, bool cancel) {
  static std::string current;
  static std::chrono::steady_clock::time_point started;
  auto now = std::chrono::steady_clock::now();
  if (current != title + detail || percent <= 0) {
    current = title + detail;
    started = now;
  }
  std::string left;
  int seconds = std::chrono::duration_cast<std::chrono::seconds>(now - started).count();
  if (percent > 3 && seconds > 2) {
    int remaining = std::max(1, seconds * (100 - percent) / percent);
    left = remaining > 90 ? std::to_string(remaining / 60 + 1) + " min left"
                          : std::to_string(remaining) + " s left";
  }
  Work work{ &tone, shape, title, detail, percent, percent < 0 ? "Working" : detail, left, {},
             cancel };
  app.ui->SetPainter([work](const ScreenRecoveryUI::Live&) { PaintWork(work); });
}

}  // namespace lightning

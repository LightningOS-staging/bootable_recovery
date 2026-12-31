// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>

#include <android-base/file.h>
#include <android-base/parseint.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>

#include "partitions.h"

namespace fs = std::filesystem;

namespace lightning {

namespace {

constexpr const char* kFolder = "/LightningRecovery/backups";
constexpr const char* kManifest = "lightning.backup";
constexpr const char* kMedia = "/data/media/0";

struct Group {
  const char* title;
  Icon icon;
  std::vector<std::string> partitions;
  bool logical;
  bool device_only;
};

const Group kGroups[] = {
  { "Boot", Icon::kRocketLaunch, { "boot", "init_boot", "vendor_boot", "dtbo" }, false, false },
  { "System image", Icon::kAndroid, { "system", "system_ext", "product" }, true, false },
  { "Vendor image", Icon::kInventory2, { "vendor", "odm", "vendor_dlkm" }, true, false },
  { "Modem and calibration", Icon::kMemory,
    { "persist", "nvram", "nvdata", "nvcfg", "protect1", "protect2", "proinfo", "modemst1",
      "modemst2", "fsg", "efs", "sec_efs" },
    false, true },
};

const Group* GroupOf(const std::string& name) {
  for (const auto& group : kGroups) {
    if (std::find(group.partitions.begin(), group.partitions.end(), name) != group.partitions.end()) {
      return &group;
    }
  }
  return nullptr;
}

struct Part {
  std::string name;
  uint64_t size;
  std::string sha256;
};

struct Manifest {
  std::string device;
  std::string date;
  std::string serial;
  bool gzip = false;
  std::vector<Part> parts;
  std::optional<Part> files;
};

std::optional<Manifest> ReadManifest(const std::string& dir) {
  std::string content;
  if (!android::base::ReadFileToString(dir + "/" + kManifest, &content)) return std::nullopt;
  Manifest manifest;
  for (const auto& line : android::base::Split(content, "\n")) {
    if (android::base::StartsWith(line, "device=")) manifest.device = line.substr(7);
    if (android::base::StartsWith(line, "date=")) manifest.date = line.substr(5);
    if (android::base::StartsWith(line, "serial=")) manifest.serial = line.substr(7);
    if (line == "compression=gzip") manifest.gzip = true;
    if (android::base::StartsWith(line, "files=")) {
      auto fields = android::base::Split(line.substr(6), " ");
      Part files{ "Internal storage", 0, "" };
      if (fields.size() != 2 || !android::base::ParseUint(fields[0], &files.size) ||
          fields[1].size() != 64) {
        return std::nullopt;
      }
      files.sha256 = fields[1];
      manifest.files = files;
    }
    if (android::base::StartsWith(line, "part=")) {
      auto fields = android::base::Split(line.substr(5), " ");
      Part part;
      if (fields.size() != 3 || !GroupOf(fields[0]) ||
          !android::base::ParseUint(fields[1], &part.size) || fields[2].size() != 64) {
        return std::nullopt;
      }
      part.name = fields[0];
      part.sha256 = fields[2];
      manifest.parts.push_back(part);
    }
  }
  if (manifest.parts.empty() && !manifest.files) return std::nullopt;
  return manifest;
}

std::string ImagePath(const std::string& dir, const std::string& name, bool gzip) {
  return dir + "/" + name + (gzip ? ".img.gz" : ".img");
}

std::string FilesPath(const std::string& dir, bool gzip) {
  return dir + (gzip ? "/internal.tar.gz" : "/internal.tar");
}

bool ValidName(const std::optional<std::string>& name) {
  return name && !name->empty() && (*name)[0] != '.' && name->find('/') == std::string::npos;
}

uint64_t FreeSpace(const std::string& path) {
  struct statvfs info;
  if (statvfs(path.c_str(), &info) != 0) return 0;
  return static_cast<uint64_t>(info.f_bavail) * info.f_frsize;
}

std::string Stamp() {
  time_t now = time(nullptr);
  tm local;
  localtime_r(&now, &local);
  char text[32];
  strftime(text, sizeof(text), "%Y-%m-%d_%H%M", &local);
  return text;
}

Progress Report(App& app, const std::string& title, const std::string& name, uint64_t size) {
  return [&app, title, name, size, last = -1](uint64_t done) mutable {
    int percent = size ? done * 100 / size : 0;
    if (percent != last) ShowWorking(app, title, name, last = percent);
  };
}

void Result(App& app, bool ok, const std::string& title, const std::string& body) {
  app.ResetInput();
  app.Message(Shape::kSunny, ok ? kBackup : kWipe, ok ? Icon::kCheck : Icon::kWarning, title, body);
}

void RunBackup(App& app, const Storage& storage, const std::string& name,
               const std::vector<std::string>& partitions, bool logical, bool files, bool gzip) {
  std::string error;
  if (logical && !MapLogical(&error)) return Result(app, false, "Backup failed", error);
  uint64_t total = 0;
  std::vector<std::pair<std::string, std::string>> sources;
  for (const auto& partition : partitions) {
    if (auto device = PartitionDevice(partition)) {
      sources.emplace_back(partition, *device);
      total += DeviceSize(*device);
    }
  }
  if (sources.empty() && !files) return Result(app, false, "Backup failed", "No partitions were found.");
  std::string dir = storage.path + kFolder + "/" + name;
  std::error_code ec;
  if (fs::exists(dir, ec)) return Result(app, false, "Backup failed", "That name already exists.");
  fs::create_directories(dir, ec);
  if (ec) return Result(app, false, "Backup failed", ec.message());
  if (!gzip && FreeSpace(dir) < total) {
    fs::remove(dir, ec);
    return Result(app, false, "Not enough space", HumanSize(total) + " is needed.");
  }

  std::string manifest = "device=" + android::base::GetProperty("ro.product.device", "") +
                         "\nserial=" + android::base::GetProperty("ro.boot.serialno", "") +
                         "\ndate=" + Stamp() + "\ncompression=" + (gzip ? "gzip" : "none") + "\n";
  bool ok = true;
  for (const auto& [partition, device] : sources) {
    uint64_t size = DeviceSize(device);
    uint64_t bytes = 0;
    std::string sha;
    ok = CopyImage(device, false, ImagePath(dir, partition, gzip), gzip, &bytes, &sha,
                   Report(app, "Backing up", partition, size)) &&
         bytes == size;
    if (!ok) break;
    manifest += android::base::StringPrintf("part=%s %llu %s\n", partition.c_str(),
                                            static_cast<unsigned long long>(bytes), sha.c_str());
  }
  std::string log;
  if (ok && files) {
    ShowWorking(app, "Backing up", "Internal storage", -1);
    std::string archive = FilesPath(dir, gzip);
    uint64_t bytes = 0;
    std::string sha;
    ok = Execute({ "tar", gzip ? "-czf" : "-cf", archive, "-C", kMedia,
                   "--exclude=./LightningRecovery", "." }, &log) == 0 &&
         CopyImage(archive, false, "", false, &bytes, &sha,
                   Report(app, "Checking", "Internal storage", fs::file_size(archive, ec)));
    manifest += android::base::StringPrintf("files=%llu %s\n",
                                            static_cast<unsigned long long>(bytes), sha.c_str());
    app.ui->Print("%s\n", log.c_str());
  }
  ok = ok && android::base::WriteStringToFile(manifest, dir + "/" + kManifest);
  if (!ok) {
    fs::remove_all(dir, ec);
  } else {
    for (const auto& path : { storage.path + "/LightningRecovery", storage.path + kFolder, dir }) {
      OwnByMedia(path);
    }
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      OwnByMedia(it->path());
    }
  }
  sync();
  Result(app, ok, ok ? "Backup complete" : "Backup failed",
         ok ? name : "Writing failed. FAT32 cards cannot hold files over 4 GB.");
}

std::string Damaged(App& app, const std::string& dir, const Manifest& manifest) {
  for (const auto& part : manifest.parts) {
    uint64_t bytes = 0;
    std::string sha;
    if (!CopyImage(ImagePath(dir, part.name, manifest.gzip), manifest.gzip, "", false, &bytes, &sha,
                   Report(app, "Checking backup", part.name, part.size)) ||
        bytes != part.size || sha != part.sha256) {
      return part.name;
    }
  }
  if (manifest.files) {
    uint64_t bytes = 0;
    std::string sha;
    if (!CopyImage(FilesPath(dir, manifest.gzip), false, "", false, &bytes, &sha,
                   Report(app, "Checking backup", manifest.files->name, manifest.files->size)) ||
        bytes != manifest.files->size || sha != manifest.files->sha256) {
      return manifest.files->name;
    }
  }
  return "";
}

void RunRestore(App& app, const std::string& dir, const Manifest& manifest) {
  if (manifest.parts.empty() && !manifest.files) return;
  if (!manifest.parts.empty() &&
      manifest.device != android::base::GetProperty("ro.product.device", "")) {
    return Result(app, false, "Wrong device", "This backup is from " + manifest.device + ".");
  }
  if (manifest.files && access(kMedia, W_OK) != 0) {
    return Result(app, false, "Internal storage is read only",
                  "Unlock it and allow changes, or leave its files out of this restore.");
  }
  std::string names;
  bool logical = false;
  bool device_only = false;
  for (const auto& part : manifest.parts) {
    names += (names.empty() ? "" : ", ") + part.name;
    logical |= GroupOf(part.name)->logical;
    device_only |= GroupOf(part.name)->device_only;
  }
  if (device_only && (manifest.serial.empty() ||
                      manifest.serial != android::base::GetProperty("ro.boot.serialno", ""))) {
    return Result(app, false, "Different phone",
                  "Modem and calibration data only restore to the phone they came from.");
  }
  if (manifest.files) names += (names.empty() ? "" : ", ") + std::string("internal storage files");
  std::string warning = device_only ? " Bad modem data can stop calls and mobile data." : "";
  if (!app.Confirm("Restore this backup?", "Overwrites " + names + "." + warning,
                   "Hold power for 3 seconds to restore", Icon::kRestore)) {
    return;
  }
  std::string error;
  if (logical && !MapLogical(&error)) return Result(app, false, "Restore failed", error);

  std::vector<std::string> devices;
  for (const auto& part : manifest.parts) {
    auto device = PartitionDevice(part.name);
    if (!device || DeviceSize(*device) != part.size) {
      return Result(app, false, "Restore refused",
                    part.name + " does not match the partition size. Nothing was written.");
    }
    devices.push_back(*device);
  }
  std::string damaged = Damaged(app, dir, manifest);
  if (!damaged.empty()) {
    return Result(app, false, "Backup is damaged",
                  damaged + " failed its checksum. Nothing was written.");
  }
  *app.save_log = true;
  for (size_t i = 0; i < manifest.parts.size(); ++i) {
    const Part& part = manifest.parts[i];
    if (!WritePartition(ImagePath(dir, part.name, manifest.gzip), manifest.gzip, devices[i],
                        part.sha256, Report(app, "Restoring", part.name, part.size), &error)) {
      return Result(app, false, "Restore failed", error);
    }
  }
  if (manifest.files) {
    ShowWorking(app, "Restoring", manifest.files->name, -1);
    std::string log;
    int status = Execute({ "tar", manifest.gzip ? "-xzf" : "-xf", FilesPath(dir, manifest.gzip), "-C",
                           kMedia }, &log);
    OwnTree(kMedia);
    app.ui->Print("%s\n", log.c_str());
    if (status != 0) {
      sync();
      return Result(app, false, "Some files were not restored", "Read the recovery log for the list.");
    }
  }
  sync();
  Result(app, true, "Restore complete", names);
}

}  // namespace

void BackupPage(App& app) {
  bool selected[std::size(kGroups)] = { true };
  bool files = false;
  bool gzip = true;
  std::string name = Stamp();
  app.Show([&](Frame& frame) {
    auto storage = app.CurrentStorage();
    bool usable = storage && storage->persistent;
    frame.Header(kBackup, "Backup",
                 usable ? "To " + storage->label + " - " + HumanSize(FreeSpace(storage->path)) + " free"
                        : "No storage for backups",
                 Icon::kBackup);
    std::vector<Item> items;
    for (size_t i = 0; i < std::size(kGroups); ++i) {
      uint64_t size = 0;
      for (const auto& partition : kGroups[i].partitions) {
        if (auto device = PartitionDevice(partition)) size += DeviceSize(*device);
      }
      if (!size && !kGroups[i].logical) continue;
      std::string detail = size ? HumanSize(size) : "Size shown when mapped";
      items.push_back({ kGroups[i].icon, kGroups[i].title, detail,
                        [&, i] { selected[i] = !selected[i]; }, selected[i] });
    }
    bool can_files = usable && DataReadable() && !android::base::StartsWith(storage->path, "/data/");
    if (can_files) {
      items.push_back({ Icon::kFolder, "Internal storage files", "Photos, downloads, no app data",
                        [&] { files = !files; }, files });
    }
    frame.List(kBackup, items);
    std::vector<Item> options;
    options.push_back({ Icon::kSdCard, "Storage", storage ? storage->label : "",
                        [&] { app.PickStorage(); } });
    options.push_back({ Icon::kEdit, "Name", name, [&] {
                         auto text = app.Prompt("Backup name", name);
                         if (ValidName(text)) name = *text;
                       } });
    options.push_back(
        { Icon::kFolderZip, "Compression", gzip ? "Fast" : "Off", [&] { gzip = !gzip; } });
    frame.List(kBackup, options);
    if (!usable) return;
    frame.Bottom(74);
    frame.Button("Back up", Icon::kSave, kBackup.accent, kBackup.on_accent, [&, storage, can_files] {
      std::vector<std::string> partitions;
      bool logical = false;
      for (size_t i = 0; i < std::size(kGroups); ++i) {
        if (!selected[i]) continue;
        logical |= kGroups[i].logical;
        partitions.insert(partitions.end(), kGroups[i].partitions.begin(),
                          kGroups[i].partitions.end());
      }
      if (!partitions.empty() || (files && can_files)) {
        RunBackup(app, *storage, name, partitions, logical, files && can_files, gzip);
        name = Stamp();
      }
    });
  });
}

static void BackupDetails(App& app, const std::string& dir, const Manifest& manifest) {
  std::vector<bool> chosen;
  for (const auto& part : manifest.parts) chosen.push_back(!GroupOf(part.name)->device_only);
  bool files = manifest.files && manifest.parts.empty();
  std::string name = fs::path(dir).filename();
  app.Show([&](Frame& frame) {
    frame.Header(kRestore, name, manifest.device + " - " + manifest.date, Icon::kRestore);
    std::vector<Item> items;
    for (size_t i = 0; i < manifest.parts.size(); ++i) {
      items.push_back({ GroupOf(manifest.parts[i].name)->icon, manifest.parts[i].name,
                        HumanSize(manifest.parts[i].size), [&, i] { chosen[i] = !chosen[i]; },
                        static_cast<bool>(chosen[i]) });
    }
    if (manifest.files) {
      items.push_back({ Icon::kFolder, manifest.files->name, HumanSize(manifest.files->size),
                        [&] { files = !files; }, files });
    }
    frame.List(kRestore, items);
    std::vector<Item> tools;
    tools.push_back({ Icon::kVerified, "Check backup", "Compare every checksum", [&] {
                       std::string damaged = Damaged(app, dir, manifest);
                       Result(app, damaged.empty(),
                              damaged.empty() ? "Backup is good" : "Backup is damaged",
                              damaged.empty() ? name : damaged + " failed its checksum.");
                     } });
    if (access(dir.c_str(), W_OK) == 0) {
      tools.push_back({ Icon::kEdit, "Rename", "", [&] {
                         auto text = app.Prompt("Backup name", name);
                         if (!ValidName(text) || *text == name) return;
                         std::string target = fs::path(dir).parent_path() / *text;
                         if (access(target.c_str(), F_OK) == 0 ||
                             rename(dir.c_str(), target.c_str()) != 0) {
                           return Result(app, false, "Could not rename", "Try another name.");
                         }
                         sync();
                         app.Back();
                       } });
      tools.push_back({ Icon::kDelete, "Delete", "", [&] {
                         if (!app.Confirm("Delete backup?", name + " is deleted for good.",
                                          "Hold power for 3 seconds to delete",
                                          Icon::kDeleteForever)) {
                           return;
                         }
                         std::error_code ec;
                         fs::remove_all(dir, ec);
                         sync();
                         if (ec) Result(app, false, "Could not delete", ec.message());
                         app.Back();
                       } });
    }
    frame.List(kRestore, tools);
    frame.Bottom(74);
    frame.Button("Restore selected", Icon::kRestore, kRestore.accent, kRestore.on_accent, [&] {
      Manifest picked = manifest;
      picked.parts.clear();
      for (size_t i = 0; i < manifest.parts.size(); ++i) {
        if (chosen[i]) picked.parts.push_back(manifest.parts[i]);
      }
      if (!files) picked.files.reset();
      RunRestore(app, dir, picked);
    });
  });
}

void RestorePage(App& app) {
  app.Show([&](Frame& frame) {
    auto storage = app.CurrentStorage();
    frame.Header(kRestore, "Restore", "Choose a backup", Icon::kRestore);
    std::vector<Item> items;
    std::error_code ec;
    if (storage) {
      for (fs::directory_iterator it(storage->path + kFolder, ec), end; !ec && it != end;
           it.increment(ec)) {
        std::string dir = it->path();
        auto manifest = ReadManifest(dir);
        if (!manifest) continue;
        std::string names;
        uint64_t size = manifest->files ? manifest->files->size : 0;
        for (const auto& part : manifest->parts) {
          names += (names.empty() ? "" : ", ") + part.name;
          size += part.size;
        }
        if (manifest->files) names += (names.empty() ? "" : ", ") + std::string("files");
        items.push_back({ Icon::kHistory, it->path().filename(), HumanSize(size) + " - " + names,
                          [&, dir, manifest] { BackupDetails(app, dir, *manifest); } });
      }
    }
    if (items.empty()) {
      frame.Label("NO BACKUPS ON THIS STORAGE");
    } else {
      frame.List(kRestore, items);
    }
    frame.Bottom(74);
    frame.Button("Choose storage", Icon::kUsb, kRestore.accent, kRestore.on_accent,
                 [&] { app.PickStorage(); });
  });
}

}  // namespace lightning

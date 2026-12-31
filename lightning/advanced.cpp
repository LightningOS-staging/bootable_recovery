// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <stdlib.h>
#include <sys/klog.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>

#include <android-base/file.h>
#include <android-base/properties.h>

#include "partitions.h"

namespace lightning {

namespace {

std::string KernelLog() {
  std::string log(1 << 20, '\0');
  int size = klogctl(3, log.data(), log.size());
  log.resize(size > 0 ? size : 0);
  return log;
}

void SaveLogs(App& app) {
  auto storage = app.CurrentStorage();
  if (!storage) return;
  std::string dir = storage->path + "/LightningRecovery";
  mkdir(dir.c_str(), 0775);
  OwnByMedia(dir);
  std::string log;
  android::base::ReadFileToString("/tmp/recovery.log", &log);
  bool ok = android::base::WriteStringToFile(log, dir + "/recovery.log") &&
            android::base::WriteStringToFile(KernelLog(), dir + "/kernel.log");
  OwnByMedia(dir + "/recovery.log");
  OwnByMedia(dir + "/kernel.log");
  sync();
  app.Message(Shape::kSunny, ok ? kBackup : kWipe, ok ? Icon::kSave : Icon::kWarning,
              ok ? "Logs saved" : "Could not save", ok ? storage->label + "/LightningRecovery" : dir);
}

void CopyRecovery(App& app) {
  std::string suffix = SlotSuffix();
  std::string other = suffix == "_a" ? "_b" : "_a";
  std::string source = "/dev/block/by-name/recovery" + suffix;
  std::string target = "/dev/block/by-name/recovery" + other;
  if (DeviceSize(source) == 0 || DeviceSize(source) != DeviceSize(target)) return;
  if (!app.Confirm("Flash recovery to both slots?",
                   "This copies the running recovery over the other slot.",
                   "Hold power for 3 seconds to flash", Icon::kContentCopy)) {
    return;
  }
  uint64_t size = DeviceSize(source);
  std::string error;
  int last = -1;
  bool ok = WritePartition(source, false, target, "", [&](uint64_t done) {
    int percent = done * 100 / size;
    if (percent != last) ShowWorking(app, "Copying recovery", other, last = percent);
  }, &error);
  app.ResetInput();
  app.Message(Shape::kSunny, ok ? kBackup : kWipe, ok ? Icon::kCheck : Icon::kWarning,
              ok ? "Recovery copied" : "Copy failed", ok ? "Both slots now match." : error);
}

std::string Torch() {
  std::error_code ec;
  for (std::filesystem::directory_iterator it("/sys/class/leds", ec), end; !ec && it != end;
       it.increment(ec)) {
    std::string name = it->path().filename();
    std::string control = it->path() / "brightness";
    if ((name.find("torch") != std::string::npos || name.find("flashlight") != std::string::npos) &&
        access(control.c_str(), W_OK) == 0) {
      return control;
    }
  }
  return "";
}

}  // namespace

void AdvancedPage(App& app) {
  const std::string torch = Torch();
  std::string value;
  android::base::ReadFileToString(torch, &value);
  bool lit = atoi(value.c_str()) > 0;
  app.Show([&](Frame& frame) {
    frame.Header(kAdvanced, "Advanced", "Tools", Icon::kBuild);
    std::vector<Item> items;
    items.push_back({ Icon::kCable, "ADB sideload", "Send a zip from your computer",
                      [&] { SideloadPage(app); } });
    if (android::base::GetProperty("ro.adb.secure.recovery", "") != "0" && app.trusted) {
      items.push_back({ Icon::kAdb, "Enable ADB", "Shell access from your computer",
                        [&] { app.Leave(Device::ENABLE_ADB); } });
    }
    items.push_back({ Icon::kDescription, "Recovery log", "View", [&] {
                       std::string log;
                       android::base::ReadFileToString("/tmp/recovery.log", &log);
                       app.View("Recovery log", log);
                     } });
    items.push_back({ Icon::kBugReport, "Kernel log", "dmesg",
                      [&] { app.View("Kernel log", KernelLog()); } });
    items.push_back({ Icon::kSave, "Save logs", "To the selected storage", [&] { SaveLogs(app); } });
    if (app.trusted && !SlotSuffix().empty() && DeviceSize("/dev/block/by-name/recovery_a") &&
        DeviceSize("/dev/block/by-name/recovery_b")) {
      items.push_back({ Icon::kContentCopy, "Flash current recovery to both slots", "",
                        [&] { CopyRecovery(app); } });
    }
    if (!torch.empty()) {
      items.push_back({ Icon::kBrightness6, "Flashlight", "",
                        [&] {
                          std::string level = "0";
                          if (!lit) {
                            android::base::ReadFileToString(
                                torch.substr(0, torch.rfind('/')) + "/max_brightness", &level);
                            int maximum = atoi(level.c_str());
                            level = std::to_string(maximum > 1 ? maximum / 2 : 1);
                          }
                          if (android::base::WriteStringToFile(level, torch)) lit = !lit;
                        },
                        lit });
    }
    items.push_back({ Icon::kList, "Classic menu", "Text menu", [&] { app.Classic(); } });
    frame.List(kAdvanced, items);
  });
}

}  // namespace lightning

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

#include "install/snapshot_utils.h"
#include "partitions.h"
#include "recovery_utils/roots.h"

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
  app.Toast(ok ? "Logs saved to " + storage->label : "Could not save to " + storage->label);
}

void CopyRecovery(App& app) {
  std::string suffix = SlotSuffix();
  std::string other = suffix == "_a" ? "_b" : "_a";
  std::string source = "/dev/block/by-name/recovery" + suffix;
  std::string target = "/dev/block/by-name/recovery" + other;
  if (DeviceSize(source) == 0 || DeviceSize(source) != DeviceSize(target)) return;
  if (!app.Confirm("Flash recovery to both slots?",
                   "This copies the running recovery over the other slot.",
                   "Hold to flash", Icon::kContentCopy)) {
    return;
  }
  uint64_t size = DeviceSize(source);
  std::string error;
  int last = -1;
  bool ok = WritePartition(source, false, target, "", [&](uint64_t done) {
    int percent = done * 100 / size;
    if (percent != last) ShowWorking(app, "Copying recovery", other, last = percent, kMount, Shape::kScallop);
    return true;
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

void FinishUpdate(App& app) {
  if (!app.Confirm("Finish the update?",
                   "Completes an update that is still being applied. The phone must stay on.",
                   "Hold to finish", Icon::kPublishedWithChanges, kReboot, Shape::kClover)) {
    return;
  }
  *app.save_log = true;
  ShowWorking(app, "Finishing the update", "This can take several minutes", -1, kReboot,
              Shape::kClover);
  bool ok = FinishPendingSnapshotMerges(app.device);
  app.ResetInput();
  app.Message(Shape::kCookie, ok ? kBackup : kWipe, ok ? Icon::kCheck : Icon::kWarning,
              ok ? "Nothing left to finish" : "Not finished",
              ok ? "No update is waiting." : "Read the recovery log for details.");
}

void FixLabels(App& app) {
  if (!DataReadable() || DataReadOnly()) return MountPage(app);
  ShowWorking(app, "Fixing file labels", "Internal storage", -1, kRestore, Shape::kFlower);
  std::string log;
  int result = Execute({ "restorecon", "-RF", "/data/media" }, &log);
  OwnTree("/data/media/0");
  sync();
  app.ui->Print("%s\n", log.c_str());
  app.ResetInput();
  app.Toast(result == 0 ? "File labels fixed" : "Some labels were not fixed");
}

}  // namespace

void AdvancedPage(App& app) {
  const std::string torch = Torch();
  std::string value;
  android::base::ReadFileToString(torch, &value);
  bool lit = atoi(value.c_str()) > 0;
  app.Show([&](Frame& frame) {
    frame.Header(kAdvanced, "Advanced", "Tools and logs", Icon::kBuild, Shape::kClover);
    auto item = [](Icon icon, const Tone& tone, const char* title, const std::string& subtitle,
                   std::function<void()> action) {
      return Item{ icon,         title, subtitle, std::move(action), std::nullopt, nullptr, false,
                   &tone };
    };
    auto storage = app.CurrentStorage();
    frame.Label("Computer");
    std::vector<Item> computer;
    computer.push_back(item(Icon::kCable, kAdvanced, "Sideload", "Send a zip over USB",
                            [&] { SideloadPage(app); }));
    if (android::base::GetProperty("ro.adb.secure.recovery", "") != "0" && app.trusted) {
      computer.push_back(item(Icon::kAdb, kAdvanced, "Debugging over USB",
                              "A computer can open a shell", [&] { app.Leave(Device::ENABLE_ADB); }));
    }
    frame.List(kAdvanced, computer);

    frame.Label("Logs");
    auto save = [&] { SaveLogs(app); };
    std::vector<Item> logs;
    logs.push_back(item(Icon::kDescription, kTerminal, "Recovery log", "What happened since starting",
                        [&, save] {
                          std::string log;
                          android::base::ReadFileToString("/tmp/recovery.log", &log);
                          app.View("Recovery log", log, save);
                        }));
    logs.push_back(item(Icon::kBugReport, kTerminal, "Kernel log", "Hardware and driver messages",
                        [&, save] { app.View("Kernel log", KernelLog(), save); }));
    logs.push_back(item(Icon::kSave, kBackup, "Save logs", storage ? storage->label : "", save));
    frame.List(kAdvanced, logs);

    frame.Label("System");
    std::vector<Item> system;
    if (android::base::GetBoolProperty("ro.virtual_ab.enabled", false)) {
      system.push_back(item(Icon::kPublishedWithChanges, kReboot, "Finish a pending update",
                            "Without starting Android", [&] { FinishUpdate(app); }));
    }
    if (android::base::GetBoolProperty("ro.boot.dynamic_partitions", false)) {
      bool mapped = logical_partitions_mapped();
      system.push_back(item(Icon::kEject, kMount, "Release system partitions",
                            mapped ? "Before flashing or resizing them" : "Nothing is in use",
                            [&, mapped] {
                              std::string error;
                              if (!mapped) return;
                              bool ok = ReleaseSystem(&error);
                              app.Toast(ok ? "System partitions released" : error);
                            }));
    }
    if (app.trusted && !SlotSuffix().empty() && DeviceSize("/dev/block/by-name/recovery_a") &&
        DeviceSize("/dev/block/by-name/recovery_b")) {
      system.push_back(item(Icon::kContentCopy, kMount, "Copy recovery to the other slot", "",
                            [&] { CopyRecovery(app); }));
    }
    if (app.trusted && volume_for_mount_point("/data")) {
      system.push_back(item(Icon::kLabel, kRestore, "Fix file labels",
                            "If apps cannot open restored files", [&] { FixLabels(app); }));
    }
    if (!system.empty()) frame.List(kAdvanced, system);

    frame.Label("More");
    std::vector<Item> items;
    if (!torch.empty()) {
      items.push_back(item(Icon::kFlashlightOn, kFiles, "Flashlight", lit ? "On" : "Off", [&] {
        std::string level = "0";
        if (!lit) {
          android::base::ReadFileToString(torch.substr(0, torch.rfind('/')) + "/max_brightness",
                                          &level);
          int maximum = atoi(level.c_str());
          level = std::to_string(maximum > 1 ? maximum / 2 : 1);
        }
        if (android::base::WriteStringToFile(level, torch)) lit = !lit;
      }));
      items.back().checked = lit;
      items.back().toggle = true;
    }
    items.push_back(item(Icon::kScreenshot, kRestore, "Screenshot",
                         "Press both volume keys on any page", nullptr));
    items.push_back(item(Icon::kList, kTerminal, "Classic menu", "Plain text, keys only",
                         [&] { app.Classic(); }));
    frame.List(kAdvanced, items);
  });
}

}  // namespace lightning

// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <ctype.h>

#include <android-base/properties.h>
#include <android-base/strings.h>

#include "otautil/sysutil.h"
#include "../recovery.h"

namespace lightning {

void RebootPage(App& app) {
  std::string suffix = android::base::GetProperty("ro.boot.slot_suffix", "");
  bool ab = android::base::GetBoolProperty("ro.build.ab_update", false) && suffix.size() == 2;
  std::string slot = ab ? std::string(1, toupper(suffix[1])) : "";
  app.Show([&](Frame& frame) {
    frame.Header(kReboot, "Restart", "Choose where to go", Icon::kRestartAlt, Shape::kClover);
    struct Target {
      Icon icon;
      Shape shape;
      const Tone& tone;
      const char* label;
      std::function<void()> action;
    };
    std::vector<Target> targets = {
      { Icon::kAndroid, Shape::kCookie, kBackup, "System", [&] { app.Leave(Device::REBOOT); } },
      { Icon::kHealing, Shape::kSunny, kInstall, "Recovery",
        [&] { app.Leave(Device::REBOOT_RECOVERY); } },
      { Icon::kBolt, Shape::kScallop, kMount, "Bootloader",
        [&] { app.Leave(Device::REBOOT_BOOTLOADER); } },
    };
    if (android::base::GetBoolProperty("ro.boot.dynamic_partitions", false) ||
        android::base::GetBoolProperty("ro.fastbootd.available", false)) {
      targets.push_back({ Icon::kDeveloperMode, Shape::kFlower, kRestore, "Fastbootd",
                          [&] { app.Leave(Device::ENTER_FASTBOOT); } });
    }
    float half = (frame.width - 8) / 2;
    for (size_t i = 0; i < targets.size(); ++i) {
      const Target& target = targets[i];
      Rect rect{ frame.left + (i % 2) * (half + 8), frame.y + (i / 2) * 114, half, 106 };
      frame.canvas.Round(rect, 28, target.tone.container);
      frame.canvas.DrawShape(target.shape, rect.x + 35, rect.y + 35, 42, target.tone.accent);
      frame.canvas.DrawIcon(target.icon, rect.x + 35, rect.y + 35, 21, target.tone.on_accent);
      frame.canvas.Text(rect.x + 14, rect.y + 68, target.label, 19, target.tone.on_container,
                        Font::kBold);
      frame.Add(rect, 28, target.action);
    }
    frame.y += (targets.size() + 1) / 2 * 114 + 4;
    if (ab) {
      frame.Label("Start from slot");
      frame.Segments(kReboot,
                     { slot == "A" ? "Slot A, active" : "Slot A", slot == "B" ? "Slot B, active" : "Slot B" },
                     slot == "B", [&](int index) {
        const std::string name = index ? "B" : "A";
        if (name == slot) return;
        if (!app.Confirm("Switch to slot " + name + "?",
                         "The next start uses that slot. It may not hold a working system.",
                         "Hold to switch", Icon::kSwapHoriz, kReboot, Shape::kClover)) {
          return;
        }
        if (switch_slot(app.device, name)) {
          slot = name;
          app.Toast("Slot " + name + " is active");
        } else {
          app.Message(Shape::kTriangle, kWipe, Icon::kWarning, "Slot not changed",
                      "The boot control service refused the change.");
        }
      });
    }
    std::vector<Item> items;
    if (android::base::EqualsIgnoreCase(
            android::base::GetProperty("ro.product.manufacturer", ""), "samsung")) {
      items.push_back({ Icon::kDownload, "Download mode", "", [] { Reboot("download"); } });
    }
    items.push_back(
        { Icon::kPowerSettingsNew, "Power off", "", [&] { app.Leave(Device::SHUTDOWN); } });
    frame.List(kTerminal, items);
  });
}

}  // namespace lightning

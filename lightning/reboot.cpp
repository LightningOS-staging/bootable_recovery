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
    frame.Header(kReboot, "Reboot", ab ? "Active slot " + slot : "Choose where to restart",
                 Icon::kRestartAlt);
    struct Target {
      Icon icon;
      const char* label;
      std::function<void()> action;
    };
    std::vector<Target> targets = {
      { Icon::kAndroid, "System", [&] { app.Leave(Device::REBOOT); } },
      { Icon::kHealing, "Recovery", [&] { app.Leave(Device::REBOOT_RECOVERY); } },
      { Icon::kBolt, "Bootloader", [&] { app.Leave(Device::REBOOT_BOOTLOADER); } },
    };
    if (android::base::GetBoolProperty("ro.boot.dynamic_partitions", false) ||
        android::base::GetBoolProperty("ro.fastbootd.available", false)) {
      targets.push_back(
          { Icon::kDeveloperMode, "Fastbootd", [&] { app.Leave(Device::ENTER_FASTBOOT); } });
    }
    if (android::base::EqualsIgnoreCase(
            android::base::GetProperty("ro.product.manufacturer", ""), "samsung")) {
      targets.push_back({ Icon::kDownload, "Download mode", [] { Reboot("download"); } });
    }
    targets.push_back(
        { Icon::kPowerSettingsNew, "Power off", [&] { app.Leave(Device::SHUTDOWN); } });

    float half = (frame.width - 8) / 2;
    for (size_t i = 0; i < targets.size(); ++i) {
      Rect rect{ frame.left + (i % 2) * (half + 8), frame.y + (i / 2) * 126, half, 118 };
      float cx = rect.x + half / 2;
      frame.canvas.Round(rect, 36, kSurface);
      frame.canvas.DrawShape(Shape::kCookie, cx, rect.y + 46, 52, kReboot.accent);
      frame.canvas.DrawIcon(targets[i].icon, cx, rect.y + 46, 26, kReboot.on_accent);
      frame.canvas.TextCentered(cx, rect.y + 82, targets[i].label, 16, kText, Font::kBold);
      frame.Add(rect, 36, targets[i].action);
    }
    frame.y += (targets.size() + 1) / 2 * 126;

    if (!ab) return;
    frame.Label("BOOT SLOT");
    float x = frame.left;
    for (const std::string name : { "A", "B" }) {
      bool active = name == slot;
      Rect rect{ x, frame.y, (frame.width - 4) / 2, 60 };
      frame.canvas.Round(rect, active ? 30 : 10, active ? kReboot.accent : kHigh);
      frame.canvas.TextCentered(rect.x + rect.w / 2, rect.y + 19, "Slot " + name, 16,
                                active ? kReboot.on_accent : kText, Font::kBold);
      frame.Add(rect, active ? 30 : 10, [&, name] {
        if (name == slot) return;
        if (!app.Confirm("Switch to slot " + name + "?",
                         "The next boot uses that slot. It may not contain a working system.",
                         "Hold power for 3 seconds to switch", Icon::kSwapHoriz)) {
          return;
        }
        if (switch_slot(app.device, name)) {
          slot = name;
        } else {
          app.Message(Shape::kGem, kWipe, Icon::kWarning, "Slot not changed",
                      "The boot control service refused the change.");
        }
      });
      x += rect.w + 4;
    }
    frame.y += 70;
  });
}

}  // namespace lightning

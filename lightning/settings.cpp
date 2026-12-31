// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <unistd.h>

#include <cstdlib>
#include <iterator>

#include <android-base/stringprintf.h>

namespace lightning {

void SettingsPage(App& app) {
  app.Show([&](Frame& frame) {
    Settings& settings = app.settings;
    auto changed = [&app] {
      app.Apply();
      app.settings.Save();
    };
    frame.Header(kSettings, "Settings", "Recovery preferences", Icon::kTune);
    std::vector<Item> items;
    if (access("/sys/class/leds/vibrator/activate", W_OK) == 0 ||
        access("/sys/class/timed_output/vibrator/enable", W_OK) == 0) {
      items.push_back({ Icon::kVibration, "Vibrate on touch", "",
                        [&, changed] {
                          settings.vibrate = !settings.vibrate;
                          changed();
                        },
                        settings.vibrate });
    }
    items.push_back({ Icon::kVerified, "Always check signatures", "Ask before installing unsigned zips",
                      [&, changed] {
                        settings.check_signature = !settings.check_signature;
                        changed();
                      },
                      settings.check_signature });
    items.push_back({ Icon::kBrightness6, "Brightness",
                      settings.brightness ? std::to_string(settings.brightness) + "%" : "Default",
                      [&, changed] {
                        settings.brightness = settings.brightness >= 100
                                                  ? 25
                                                  : (settings.brightness / 25 + 1) * 25;
                        changed();
                      } });
    int minutes = std::abs(settings.timezone);
    items.push_back({ Icon::kSchedule, "Time zone",
                      android::base::StringPrintf("GMT%c%02d:%02d", settings.timezone < 0 ? '-' : '+',
                                                  minutes / 60, minutes % 60),
                      [&, changed] {
                        settings.timezone =
                            settings.timezone >= 14 * 60 ? -12 * 60 : settings.timezone + 30;
                        changed();
                      } });
    items.push_back({ Icon::kBedtime, "Screen timeout",
                      settings.timeout ? std::to_string(settings.timeout) + " seconds" : "Never",
                      [&, changed] {
                        const int choices[] = { 30, 60, 120, 300, 0 };
                        int next = 30;
                        for (size_t i = 0; i + 1 < std::size(choices); ++i) {
                          if (choices[i] == settings.timeout) next = choices[i + 1];
                        }
                        settings.timeout = next;
                        changed();
                      } });
    frame.List(kSettings, items);
  });
}

}  // namespace lightning

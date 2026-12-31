// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <iterator>

#include <android-base/stringprintf.h>

namespace lightning {

namespace {

std::string ZoneName(int timezone) {
  int minutes = std::abs(timezone);
  return android::base::StringPrintf("GMT%c%02d:%02d", timezone < 0 ? '-' : '+', minutes / 60,
                                     minutes % 60);
}

void ZonePage(App& app, const std::function<void()>& changed) {
  const int zones[] = { -720, -660, -600, -570, -540, -480, -420, -360, -300, -240, -210, -180,
                        -120, -60,  0,    60,   120,  180,  210,  240,  270,  300,  330,  345,
                        360,  390,  420,  480,  525,  540,  570,  600,  630,  660,  720,  765,
                        780,  840 };
  app.Show([&](Frame& frame) {
    frame.Header(kReboot, "Time zone", ZoneName(app.settings.timezone), Icon::kSchedule,
                 Shape::kSunny);
    std::vector<Item> items;
    for (int zone : zones) {
      items.push_back({ Icon::kSchedule, ZoneName(zone), "",
                        [&, zone] {
                          app.settings.timezone = zone;
                          changed();
                        },
                        app.settings.timezone == zone });
    }
    frame.List(kReboot, items);
  });
}

}  // namespace

void SettingsPage(App& app) {
  app.Show([&](Frame& frame) {
    Settings& settings = app.settings;
    auto changed = [&app] {
      app.Apply();
      app.settings.Save();
    };
    frame.Header(kSettings, "Settings", "How recovery looks and behaves", Icon::kTune, Shape::kFlower);
    frame.Label("Theme");
    frame.Segments(kSettings, { "Dark", "Light" }, settings.light, [&, changed](int index) {
      settings.light = index == 1;
      changed();
    });
    frame.Label(settings.brightness
                    ? "Brightness, " + std::to_string(settings.brightness) + "%"
                    : "Brightness");
    frame.Segments(kSettings, { "20", "40", "60", "80", "100" }, settings.brightness / 20 - 1,
                   [&, changed](int index) {
                     settings.brightness = (index + 1) * 20;
                     changed();
                   });
    frame.Label("Turn the screen off after");
    static constexpr int kTimeouts[] = { 30, 60, 120, 300, 0 };
    int active = std::find(std::begin(kTimeouts), std::end(kTimeouts), settings.timeout) - kTimeouts;
    frame.Segments(kSettings, { "30 s", "1 min", "2 min", "5 min", "Never" }, active,
                   [&, changed](int index) {
                     settings.timeout = kTimeouts[index];
                     changed();
                   });
    frame.Label("General");
    std::vector<Item> items;
    if (access("/sys/class/leds/vibrator/activate", W_OK) == 0 ||
        access("/sys/class/timed_output/vibrator/enable", W_OK) == 0) {
      items.push_back({ Icon::kVibration, "Vibrate on touch", "",
                        [&, changed] {
                          settings.vibrate = !settings.vibrate;
                          changed();
                        },
                        settings.vibrate, nullptr, true });
    }
    items.push_back({ Icon::kVerified, "Always check signatures", "Asks before an unsigned zip",
                      [&, changed] {
                        settings.check_signature = !settings.check_signature;
                        changed();
                      },
                      settings.check_signature, nullptr, true, &kBackup });
    items.push_back({ Icon::kSchedule, "Time zone", ZoneName(settings.timezone),
                      [&, changed] { ZonePage(app, changed); }, std::nullopt, nullptr, false,
                      &kReboot });
    frame.List(kSettings, items);
  });
}

}  // namespace lightning

// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"
#include "decrypt.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>

#include "recovery_utils/roots.h"

namespace lightning {

namespace {

constexpr const char* kSettingsFile = "/cache/recovery/lightning.conf";

Color Mix(Color a, Color b, float amount) {
  auto blend = [amount](uint8_t from, uint8_t to) {
    return static_cast<uint8_t>(from + (to - from) * amount);
  };
  return { blend(a.r, b.r), blend(a.g, b.g), blend(a.b, b.b), 255 };
}

}  // namespace

void ApplyTheme(bool light) {
  struct Palette {
    Tone* tone;
    uint32_t dark[4];
    uint32_t light[4];
  };
  const Palette palettes[] = {
    { &kInstall, { 0x1c3a8f, 0xd9e2ff, 0xb2c5ff, 0x00174b }, { 0xd9e2ff, 0x00174b, 0x2e5bea, 0xffffff } },
    { &kWipe, { 0x7a1c16, 0xffdad5, 0xffb4ab, 0x410002 }, { 0xffdad5, 0x410002, 0xb3261e, 0xffffff } },
    { &kBackup, { 0x145a20, 0xc3f0be, 0x8fd98c, 0x002106 }, { 0xc3f0be, 0x002106, 0x2d7a33, 0xffffff } },
    { &kRestore, { 0x0f4a48, 0xbfedeb, 0x7fd4d1, 0x00201f }, { 0xbfedeb, 0x00201f, 0x0e6b69, 0xffffff } },
    { &kFiles, { 0x5a4300, 0xffe086, 0xf2c02e, 0x231a00 }, { 0xffe086, 0x231a00, 0x795900, 0xffffff } },
    { &kTerminal, { 0x36485a, 0xd9e3ee, 0xb6c8db, 0x121c26 }, { 0xd9e3ee, 0x121c26, 0x4e6072, 0xffffff } },
    { &kMount, { 0x4b3291, 0xebddff, 0xd3bbff, 0x22005d }, { 0xebddff, 0x22005d, 0x6a4fbe, 0xffffff } },
    { &kReboot, { 0x6b2c06, 0xffdbc9, 0xffb68e, 0x331100 }, { 0xffdbc9, 0x331100, 0xa0480f, 0xffffff } },
    { &kAdvanced, { 0x6e1f44, 0xffd9e4, 0xffb0ca, 0x3e001e }, { 0xffd9e4, 0x3e001e, 0xa13a66, 0xffffff } },
    { &kSettings, { 0x384b00, 0xdcf59a, 0xbfd880, 0x1a2100 }, { 0xdcf59a, 0x1a2100, 0x4d6400, 0xffffff } },
  };
  for (const auto& palette : palettes) {
    const uint32_t* c = light ? palette.light : palette.dark;
    Tone& tone = *palette.tone;
    tone = { Rgb(c[0]), Rgb(c[1]), Rgb(c[2]), Rgb(c[3]), {}, {} };
    tone.glass = light ? Mix(tone.container, Rgb(0xffffff), 0.6f)
                       : Mix(tone.container, Rgb(0x000000), 0.24f);
    tone.track = Mix(tone.container, tone.on_container, 0.22f);
  }
  kBackground = Rgb(light ? 0xf2f3fa : 0x111318);
  kSurface = Rgb(light ? 0xffffff : 0x1d2026);
  kHigh = Rgb(light ? 0xdfe2eb : 0x2e3138);
  kText = Rgb(light ? 0x191c22 : 0xe2e2e9);
  kDim = Rgb(light ? 0x44474f : 0xc4c6d0);
  kOutline = Rgb(light ? 0x74777f : 0x8e9099);
}

Frame::Frame(App& app, Scene& scene, std::vector<Hit>& hits)
    : app(app), scene(scene), canvas(scene.body), hits_(hits) {
  float column = std::min(Canvas::Width(), 520.0f);
  left = (Canvas::Width() - column) / 2 + 14;
  width = column - 28;
  scene.status = kText;
}

void Frame::Add(const Rect& rect, float radius, std::function<void()> action, bool navigation,
                bool fixed, int hold_ms) {
  hits_.push_back({ rect, radius, std::move(action), navigation, fixed, hold_ms });
}

void Frame::Header(const Tone& tone, const std::string& title, const std::string& subtitle,
                   Icon icon, Shape shape) {
  Canvas& bar = scene.fixed;
  top = subtitle.empty() ? 170 : 194;
  bar.Round({ 0, 0, Canvas::Width(), top }, 0, 40, tone.container);
  scene.status = tone.on_container;
  Rect back{ left + 4, 52, 48, 48 };
  bar.Round(back, 24, tone.glass);
  bar.DrawIcon(Icon::kArrowBack, back.x + 24, back.y + 24, 24, tone.on_container);
  App* owner = &app;
  Add(back, 24, [owner] { owner->Back(); }, true, true);
  float cx = left + width - 32;
  bar.DrawShape(shape, cx, 76, 56, tone.accent);
  bar.DrawIcon(icon, cx, 76, 28, tone.on_accent);
  bar.Text(left + 4, 118, Canvas::Fit(title, width - 8, 34, Font::kTitle), 34, tone.on_container,
           Font::kTitle);
  if (!subtitle.empty()) {
    bar.Text(left + 5, 160, Canvas::Fit(subtitle, width - 10, 14), 14, tone.on_container);
  }
  y = top + 12;
}

void Frame::List(const Tone& tone, const std::vector<Item>& items) {
  for (size_t i = 0; i < items.size(); ++i) {
    const Item& item = items[i];
    const Tone& colors = item.tone ? *item.tone : tone;
    constexpr float kRow = 64;
    Rect rect{ left, y, width, kRow };
    bool picked = item.check_action && item.checked.value_or(false);
    Color title_color = picked ? tone.on_container : kText;
    Color dim_color = picked ? tone.on_container : kDim;
    canvas.Round(rect, i == 0 ? 26 : 8, i + 1 == items.size() ? 26 : 8,
                 picked ? tone.container : kSurface);
    float middle = y + kRow / 2;
    constexpr Shape kShapes[] = { Shape::kSunny, Shape::kCookie, Shape::kFlower, Shape::kScallop,
                                  Shape::kClover };
    canvas.DrawShape(kShapes[static_cast<int>(item.icon) % std::size(kShapes)], left + 36, middle, 44,
                     colors.accent);
    canvas.DrawIcon(item.icon, left + 36, middle, 22, colors.on_accent);
    float end = item.buttons.empty() ? (item.checked && item.toggle ? 78 : 52)
                                     : 52.0f * item.buttons.size() + 6;
    float text_width = width - 71 - end;
    float title_y = item.subtitle.empty() ? middle - 10 : middle - 20;
    float subtitle_y = middle + 3;
    if (Canvas::Measure(item.title, 16, Font::kBold) <= text_width) {
      canvas.Text(left + 71, title_y, item.title, 16, title_color, Font::kBold);
    } else {
      size_t split = item.title.size();
      while (split > 1 &&
             Canvas::Measure(item.title.substr(0, split), 13, Font::kBold) > text_width) {
        split--;
      }
      title_y = item.subtitle.empty() ? middle - 17 : middle - 27;
      subtitle_y = middle + 10;
      canvas.Text(left + 71, title_y, item.title.substr(0, split), 13, title_color, Font::kBold);
      canvas.Text(left + 71, title_y + 17,
                  Canvas::Fit(item.title.substr(split), text_width, 13, Font::kBold), 13,
                  title_color, Font::kBold);
    }
    if (!item.subtitle.empty()) {
      canvas.Text(left + 71, subtitle_y, Canvas::Fit(item.subtitle, text_width, 13), 13, dim_color);
    }
    float cx = left + width - 28;
    if (item.action) {
      Add({ rect.x, rect.y, item.check_action ? width - 56 : width - (item.buttons.empty() ? 0 : end),
            kRow },
          8, item.action);
    }
    if (item.checked && item.toggle) {
      Rect track{ left + width - 66, middle - 16, 52, 32 };
      if (*item.checked) {
        canvas.Round(track, 16, tone.accent);
        canvas.Round({ track.x + 24, middle - 12, 24, 24 }, 12, tone.on_accent);
      } else {
        canvas.Round(track, 16, kOutline);
        canvas.Round({ track.x + 2, track.y + 2, 48, 28 }, 14, kSurface);
        canvas.Round({ track.x + 8, middle - 8, 16, 16 }, 8, kOutline);
      }
    } else if (item.checked) {
      Rect box{ cx - 13, middle - 13, 26, 26 };
      if (*item.checked) {
        canvas.Round(box, 9, tone.accent);
        canvas.DrawIcon(Icon::kCheck, cx, middle, 18, tone.on_accent);
      } else {
        canvas.Round(box, 9, kOutline);
        canvas.Round({ box.x + 2, box.y + 2, 22, 22 }, 7, kSurface);
      }
    } else if (!item.buttons.empty()) {
      float x = left + width - end;
      for (const auto& [icon, action] : item.buttons) {
        Rect button{ x, middle - 24, 48, 48 };
        canvas.Round(button, 24, kHigh);
        canvas.DrawIcon(icon, x + 24, middle, 22, kText);
        Add(button, 24, action);
        x += 52;
      }
    } else if (item.action) {
      canvas.DrawIcon(Icon::kChevronRight, cx, middle, 22, kDim);
    }
    if (item.check_action) Add({ left + width - 56, y, 56, kRow }, 26, item.check_action);
    y += kRow + 3;
  }
  if (!items.empty()) y += 7;
}

void Frame::Label(const std::string& text) {
  canvas.Text(left + 10, y + 5, text, 13, kDim, Font::kBold);
  y += 28;
}

void Frame::Note(const std::string& text) {
  for (const auto& line : Canvas::Wrap(text, width - 24, 14)) {
    canvas.Text(left + 12, y, line, 14, kDim);
    y += 20;
  }
  y += 10;
}

void Frame::Empty(const std::string& text) {
  auto lines = Canvas::Wrap(text, width - 48, 15);
  float height = std::max(110.0f, lines.size() * 21.0f + 40);
  canvas.Round({ left, y, width, height }, 26, kSurface);
  float line_y = y + (height - lines.size() * 21) / 2;
  for (const auto& line : lines) {
    canvas.TextCentered(left + width / 2, line_y, line, 15, kDim);
    line_y += 21;
  }
  y += height + 10;
}

void Frame::Segments(const Tone& tone, const std::vector<std::string>& labels, int active,
                     std::function<void(int)> action) {
  float cell = (width - 3 * (labels.size() - 1)) / labels.size();
  for (size_t i = 0; i < labels.size(); ++i) {
    bool on = static_cast<int>(i) == active;
    Rect rect{ left + i * (cell + 3), y, cell, 50 };
    canvas.Round(rect, on ? 25 : 12, on ? tone.accent : kSurface);
    canvas.TextCentered(rect.x + cell / 2, y + 16, labels[i], 14, on ? tone.on_accent : kText,
                        Font::kBold);
    Add(rect, on ? 25 : 12, [action, i] { action(i); });
  }
  y += 60;
}

void Frame::Path(const Tone& tone, const std::string& root, const std::string& dir,
                 std::function<void(const std::string&)> open) {
  std::vector<std::pair<std::string, std::string>> parts{ { "Top", root } };
  std::string path = root;
  for (const auto& name : android::base::Split(dir.substr(root.size()), "/")) {
    if (name.empty()) continue;
    path += "/" + name;
    parts.emplace_back(name, path);
  }
  auto measure = [&](const std::string& name) {
    return Canvas::Measure(Canvas::Fit(name, 150, 13, Font::kBold), 13, Font::kBold) + 28;
  };
  float total = 0;
  for (const auto& part : parts) total += measure(part.first) + 4;
  while (parts.size() > 2 && total > width) {
    total -= measure(parts[1].first) + 4;
    parts.erase(parts.begin() + 1);
  }
  float x = left;
  for (size_t i = 0; i < parts.size(); ++i) {
    bool last = i + 1 == parts.size();
    Rect rect{ x, y, measure(parts[i].first), 40 };
    canvas.Round(rect, 18, last ? tone.container : kSurface);
    canvas.Text(x + 14, y + 12, Canvas::Fit(parts[i].first, 150, 13, Font::kBold), 13,
                last ? tone.on_container : kText, Font::kBold);
    if (!last) Add(rect, 18, [open, target = parts[i].second] { open(target); });
    x += rect.w + 4;
  }
  y += 50;
}

void Frame::Hero(Shape shape, const Tone& tone, Icon icon, const std::string& title,
                 const std::string& body, float below) {
  float bottom = Canvas::Height() - kDockHeight - below;
  float cx = left + width / 2;
  auto titles = Canvas::Wrap(title, width - 24, 34, Font::kTitle);
  auto lines = Canvas::Wrap(body, width - 24, 15);
  float height = 178 + titles.size() * 38 + 8 + lines.size() * 21;
  bottom = std::max(bottom, 50 + height + 20);
  canvas.Round({ 0, 0, Canvas::Width(), bottom }, 0, 44, tone.container);
  scene.status = tone.on_container;
  float line_y = 42 + (bottom - 42 - height) / 2;
  canvas.DrawShape(shape, cx, line_y + 84, 168, tone.accent);
  canvas.DrawIcon(icon, cx, line_y + 84, 84, tone.on_accent);
  line_y += 178;
  for (const auto& line : titles) {
    canvas.TextCentered(cx, line_y, line, 34, tone.on_container, Font::kTitle);
    line_y += 38;
  }
  line_y += 8;
  for (const auto& line : lines) {
    canvas.TextCentered(cx, line_y, line, 15, tone.on_container);
    line_y += 21;
  }
  y = bottom + 12;
}

void Frame::Dock(const Tone& tone, const std::vector<DockButton>& buttons) {
  dock = kDockHeight;
  float base = Canvas::Height() - dock;
  scene.fixed.Fill({ 0, base, Canvas::Width(), dock + 1 }, kBackground);
  float parts = 0;
  for (const auto& button : buttons) parts += button.primary ? 1.8f : 1;
  float unit = (width - 8 * (buttons.size() - 1)) / parts;
  float x = left;
  for (const auto& button : buttons) {
    Rect rect{ x, base + 8, unit * (button.primary ? 1.8f : 1), 60 };
    Color color = button.enabled && button.primary ? tone.accent : kHigh;
    Color content = !button.enabled ? kOutline : button.primary ? tone.on_accent : kText;
    if (button.enabled && button.hold_ms) {
      scene.fixed.Round(rect, 30, tone.accent);
      scene.fixed.Round({ rect.x + 2, rect.y + 2, rect.w - 4, rect.h - 4 }, 28, tone.container);
      content = tone.on_container;
    } else {
      scene.fixed.Round(rect, 30, color);
    }
    scene.fixed.TextCentered(rect.x + rect.w / 2, rect.y + 20,
                             Canvas::Fit(button.label, rect.w - 20, 16, Font::kBold), 16, content,
                             Font::kBold);
    if (button.enabled) Add(rect, 30, button.action, false, true, button.hold_ms);
    x += rect.w + 8;
  }
}

void Frame::Actions(const std::vector<Action>& actions) {
  dock = kDockHeight;
  float base = Canvas::Height() - dock;
  scene.fixed.Fill({ 0, base, Canvas::Width(), dock + 1 }, kBackground);
  float cell = (width - 3 * (actions.size() - 1)) / actions.size();
  float x = left;
  for (const auto& action : actions) {
    Rect rect{ x, base + 8, cell, 64 };
    scene.fixed.Round(rect, 20, kHigh);
    scene.fixed.DrawIcon(action.icon, x + cell / 2, rect.y + 24, 22, kText);
    scene.fixed.TextCentered(x + cell / 2, rect.y + 39, action.label, 13, kText, Font::kBold);
    Add(rect, 20, action.action, false, true);
    x += cell + 3;
  }
}

void PaintWork(const Work& work) {
  const Tone& tone = *work.tone;
  Canvas canvas;
  float column = std::min(Canvas::Width(), 520.0f);
  float left = (Canvas::Width() - column) / 2 + 14;
  float width = column - 28;
  float cx = left + width / 2;
  size_t rows = std::min<size_t>(work.log.size(), 5);
  float bottom = Canvas::Height() - 98 - (rows ? rows * 18 + 20 : 16) - (work.cancel ? 76 : 0);
  Canvas::Clear(kBackground);
  canvas.Round({ 0, 0, Canvas::Width(), bottom }, 0, 44, tone.container);
  auto titles = Canvas::Wrap(work.title, width - 24, 34, Font::kTitle);
  float y = 42 + (bottom - 42 - 178 - titles.size() * 38 - 50) / 2;
  canvas.DrawShape(work.shape, cx, y + 84, 168, tone.accent);
  if (work.percent < 0) {
    canvas.DrawIcon(Icon::kSchedule, cx, y + 84, 80, tone.on_accent);
  } else {
    canvas.TextCentered(cx, y + 58, std::to_string(work.percent) + "%", 44, tone.on_accent,
                        Font::kTitle);
  }
  y += 178;
  for (const auto& line : titles) {
    canvas.TextCentered(cx, y, line, 34, tone.on_container, Font::kTitle);
    y += 38;
  }
  canvas.TextCentered(cx, y + 8, Canvas::Fit(work.detail, width - 24, 15), 15, tone.on_container);
  canvas.TextCentered(cx, y + 29, "Keep the phone on.", 15, tone.on_container);

  y = bottom + 12;
  canvas.Round({ left, y, width, 74 }, 28, kSurface);
  float line_left = left + 18;
  float line_width = width - 36;
  float filled = line_width * std::max(work.percent, 0) / 100;
  if (filled + 12 < line_width) {
    canvas.Round({ line_left + filled + (filled > 0 ? 8 : 0), y + 20,
                   line_width - filled - (filled > 0 ? 8 : 0), 6 }, 3, tone.track);
  }
  float phase = std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch() %
                                             std::chrono::seconds(1))
                    .count() *
                2 * static_cast<float>(M_PI);
  float step = 2 / Canvas::Unit();
  for (float x = 0; x < filled; x += step) {
    canvas.Fill({ line_left + x, y + 20 + 4 * sinf(x / 6.4f - phase), step, 6 }, tone.accent);
  }
  canvas.Text(line_left, y + 42, Canvas::Fit(work.left, line_width - 100, 14, Font::kBold), 14, kText,
              Font::kBold);
  canvas.Text(line_left + line_width - Canvas::Measure(work.right, 14, Font::kBold), y + 42,
              work.right, 14, kDim, Font::kBold);
  y += 84;
  size_t columns = std::max(1.0f, (width - 12) / Canvas::Measure("m", 12, Font::kMono));
  for (size_t i = work.log.size() - rows; i < work.log.size(); ++i) {
    canvas.Text(left + 6, y, work.log[i].substr(0, columns), 12, kDim, Font::kMono);
    y += 18;
  }
  if (work.cancel) {
    Rect rect{ left, Canvas::Height() - 80, width, 60 };
    canvas.Round(rect, 30, kHigh);
    canvas.TextCentered(cx, rect.y + 20, "Cancel", 16, kText, Font::kBold);
  }
  canvas.Replay(0);
}

void Settings::Load() {
  if (HasCache()) ensure_path_mounted(kSettingsFile);
  std::string content;
  if (!android::base::ReadFileToString(kSettingsFile, &content)) return;
  for (const auto& line : android::base::Split(content, "\n")) {
    auto pair = android::base::Split(line, "=");
    int value = 0;
    if (pair.size() != 2 || !android::base::ParseInt(pair[1], &value)) continue;
    if (pair[0] == "vibrate") vibrate = value != 0;
    if (pair[0] == "check_signature") check_signature = value != 0;
    if (pair[0] == "brightness") brightness = std::clamp(value, 0, 100);
    if (pair[0] == "timezone") timezone = std::clamp(value, -12 * 60, 14 * 60);
    if (pair[0] == "timeout") timeout = std::max(value, 0);
    if (pair[0] == "light") light = value != 0;
  }
}

void Settings::Save() const {
  if (!HasCache() || ensure_path_mounted(kSettingsFile) != 0) return;
  std::string content = android::base::StringPrintf(
      "vibrate=%d\ncheck_signature=%d\nbrightness=%d\ntimezone=%d\ntimeout=%d\nlight=%d\n",
      vibrate, check_signature, brightness, timezone, timeout, light);
  if (!android::base::WriteStringToFile(content, kSettingsFile)) {
    PLOG(WARNING) << "Failed to save " << kSettingsFile;
  }
}

App::App(Device* device, ScreenRecoveryUI* ui, bool* save_log)
    : device(device), ui(ui), save_log(save_log) {
  trusted = android::base::GetProperty("ro.boot.verifiedbootstate", "") == "orange" ||
            android::base::GetBoolProperty("ro.debuggable", false);
  settings.Load();
  Apply();
  ui->SetTouchListener([this](RecoveryUI::TouchPhase phase, const Point& point) {
    bool wake;
    {
      std::lock_guard<std::mutex> lock(touch_mutex_);
      wake = touches_.empty();
      touches_.push_back({ phase, point.x() / Canvas::Unit(), point.y() / Canvas::Unit() });
    }
    if (wake) this->ui->Wake();
  });
  ui->SetMenuPresenter(
      [this](const auto& headers, const auto& items) { return Menu(headers, items); });
}

App::~App() {
  ui->SetMenuPresenter(nullptr);
  ui->SetTouchListener(nullptr);
  ui->FlushKeys();
  switch (leave_.value_or(Device::NO_ACTION)) {
    case Device::REBOOT:
    case Device::SHUTDOWN:
    case Device::REBOOT_BOOTLOADER:
    case Device::REBOOT_RECOVERY:
    case Device::ENTER_FASTBOOT:
      break;
    default:
      ui->SetPainter(nullptr);
      ui->Redraw();
  }
}

void App::Apply() {
  ApplyTheme(settings.light);
  int minutes = std::abs(settings.timezone);
  std::string zone = android::base::StringPrintf("LCL%c%d:%02d", settings.timezone >= 0 ? '-' : '+',
                                                 minutes / 60, minutes % 60);
  setenv("TZ", zone.c_str(), 1);
  tzset();
  if (settings.brightness) ui->SetBrightness(settings.brightness);
  ui->SetScreenTimeout(settings.timeout);
}

void App::Buzz() {
  if (!settings.vibrate) return;
  if (access("/sys/class/leds/vibrator/activate", W_OK) == 0) {
    android::base::WriteStringToFile("20", "/sys/class/leds/vibrator/duration");
    android::base::WriteStringToFile("1", "/sys/class/leds/vibrator/activate");
  } else if (access("/sys/class/timed_output/vibrator/enable", W_OK) == 0) {
    android::base::WriteStringToFile("20", "/sys/class/timed_output/vibrator/enable");
  }
}

void App::Present(std::shared_ptr<const Scene> scene, float scroll, Canvas overlay) {
  bool usb = ui->IsUsbConnected();
  auto above = std::make_shared<const Canvas>(std::move(overlay));
  ui->SetPainter([scene, scroll, usb, above, background = kBackground, toast = toast_, text = kText](
                     const ScreenRecoveryUI::Live& live) {
    Canvas::Clear(background);
    scene->body.Replay(scroll);
    scene->fixed.Replay(0);

    time_t now = time(nullptr);
    tm local;
    localtime_r(&now, &local);
    char clock[8];
    strftime(clock, sizeof(clock), "%H:%M", &local);
    Canvas status;
    float right = (Canvas::Width() + std::min(Canvas::Width(), 520.0f)) / 2;
    status.Text(26, 15, clock, 13, scene->status, Font::kBold);
    std::string battery = std::to_string(live.battery) + "%";
    float x = right - 26 - Canvas::Measure(battery, 13, Font::kBold);
    status.Text(x, 15, battery, 13, scene->status, Font::kBold);
    status.DrawIcon(live.charging ? Icon::kBolt : Icon::kBattery5Bar, x - 11, 24, 17, scene->status);
    if (usb) status.DrawIcon(Icon::kUsb, x - 32, 24, 16, scene->status);
    if (!toast.empty()) {
      Rect rect{ 24, Canvas::Height() - 144, Canvas::Width() - 48, 48 };
      status.Round(rect, 18, text);
      status.TextCentered(Canvas::Width() / 2, rect.y + 15, Canvas::Fit(toast, rect.w - 32, 14), 14,
                          background, Font::kBold);
    }
    status.Replay(0);
    above->Replay(0);
  });
}

void App::ResetInput() {
  ForgetStorage();
  ui->FlushKeys();
  std::lock_guard<std::mutex> lock(touch_mutex_);
  touches_.clear();
}

bool App::Cancelled() {
  RecoveryUI::InputEvent event;
  while (ui->PollInput(&event)) {
    if (event.type() == RecoveryUI::EventType::KEY && event.key() != KEY_REFRESH &&
        device->HandleMenuKey(event.key(), true) == Device::kInvokeItem) {
      return true;
    }
  }
  Touch touch;
  bool cancelled = false;
  while (NextTouch(&touch)) {
    cancelled |= touch.phase == RecoveryUI::TouchPhase::UP && touch.y > Canvas::Height() - 84;
  }
  return cancelled;
}

bool App::NextTouch(Touch* touch) {
  std::lock_guard<std::mutex> lock(touch_mutex_);
  if (touches_.empty()) return false;
  *touch = touches_.front();
  touches_.pop_front();
  return true;
}

void App::Back() {
  if (pages_.size() > 1) *pages_.back() = false;
}

void App::Leave(Device::BuiltinAction action) {
  leave_ = action;
}

void App::Classic() {
  classic_ = true;
  leave_ = Device::NO_ACTION;
}

bool App::Hold(std::shared_ptr<const Scene> scene, float scroll, const Hit& hit, bool keys) {
  using std::chrono::steady_clock;
  auto pressed = [this] { return ui->IsKeyPressed(KEY_POWER) || ui->IsKeyPressed(KEY_ENTER); };
  std::optional<steady_clock::time_point> since;
  if (!keys) since = steady_clock::now();
  Rect rect = hit.rect;
  if (!hit.fixed) rect.y -= scroll;
  auto deadline = steady_clock::now() + std::chrono::seconds(10);
  while (!leave_) {
    RecoveryUI::InputEvent event;
    while (ui->PollInput(&event)) {
      if (event.type() == RecoveryUI::EventType::EXTRA &&
          event.key() == static_cast<int>(RecoveryUI::KeyError::INTERRUPTED)) {
        Leave(Device::KEY_INTERRUPTED);
        return false;
      }
      if (event.type() == RecoveryUI::EventType::KEY && event.key() != KEY_REFRESH &&
          event.key() != KEY_POWER && event.key() != KEY_ENTER) {
        return false;
      }
    }
    Touch touch;
    while (NextTouch(&touch)) {
      if (touch.phase == RecoveryUI::TouchPhase::UP || !rect.Contains(touch.x, touch.y)) return false;
    }
    auto now = steady_clock::now();
    if (keys) {
      if (!pressed()) {
        since.reset();
      } else if (!since) {
        since = now;
      }
      if (!since && now > deadline) return false;
    }
    int held = since ? (now - *since) / std::chrono::milliseconds(1) : 0;
    Canvas overlay;
    float filled = std::min(1.0f, held / static_cast<float>(hit.hold_ms));
    if (keys && !since) {
      overlay.Round({ 24, rect.y - 64, Canvas::Width() - 48, 48 }, 18, kText);
      overlay.TextCentered(Canvas::Width() / 2, rect.y - 49, "Hold the power key to confirm", 14,
                           kBackground, Font::kBold);
    } else {
      overlay.Round({ rect.x, rect.y, std::max(rect.h, rect.w * filled), rect.h }, hit.radius,
                    Color{ scene->status.r, scene->status.g, scene->status.b, 96 });
    }
    Present(scene, scroll, std::move(overlay));
    if (held >= hit.hold_ms) {
      while (pressed()) usleep(20 * 1000);
      return true;
    }
    usleep(16 * 1000);
  }
  return false;
}

void App::Screenshot() {
  auto storage = CurrentStorage();
  if (!storage || access(storage->path.c_str(), W_OK) != 0) return Toast("Choose a storage you can write to");
  std::string dir = storage->path + "/LightningRecovery";
  mkdir(dir.c_str(), 0775);
  OwnByMedia(dir);
  char name[40];
  time_t now = time(nullptr);
  tm local;
  localtime_r(&now, &local);
  strftime(name, sizeof(name), "/screen-%Y%m%d-%H%M%S.png", &local);
  bool saved = Canvas::SaveScreen(dir + name);
  OwnByMedia(dir + name);
  Toast(saved ? "Screenshot saved to " + storage->label : "Screenshot failed");
}

void App::Show(const Builder& build) {
  bool open = true;
  pages_.push_back(&open);
  ResetInput();

  float scroll = 0;
  float max_scroll = 0;
  float start_scroll = 0;
  float down_x = 0;
  float down_y = 0;
  bool down = false;
  bool dragging = false;
  bool keys = false;
  bool scroll_keys = false;
  int focus = -1;
  int pressed = -1;
  std::vector<Hit> hits;
  Rect pan_area{};
  std::function<void(float)> pan;
  std::function<void(float, float, bool)> draw;
  bool panning = false;
  float last_y = 0;
  float top = 0;
  float dock = 0;
  bool rebuild = true;
  bool stick = false;
  std::shared_ptr<const Scene> scene;

  auto invoke = [&](int index, bool by_key) {
    focus = index;
    Hit hit = hits[index];
    Buzz();
    if (!hit.hold_ms || Hold(scene, scroll, hit, by_key)) {
      if (hit.hold_ms) Buzz();
      hit.action();
    }
    ResetInput();
    down = false;
    pressed = -1;
    rebuild = true;
  };
  auto find = [&](float x, float y) {
    for (size_t i = 0; i < hits.size(); ++i) {
      if (hits[i].fixed && hits[i].rect.Contains(x, y)) return static_cast<int>(i);
    }
    if (y < top || y > Canvas::Height() - dock) return -1;
    for (size_t i = 0; i < hits.size(); ++i) {
      if (!hits[i].fixed && hits[i].rect.Contains(x, y + scroll)) return static_cast<int>(i);
    }
    return -1;
  };

  while (open && !leave_) {
    if (rebuild) {
      hits.clear();
      auto next = std::make_shared<Scene>();
      Frame frame(*this, *next, hits);
      build(frame);
      scroll_keys = frame.scroll_keys;
      pan_area = frame.pan_area;
      pan = frame.pan;
      draw = frame.draw;
      top = frame.top;
      dock = frame.dock;
      max_scroll = std::max(0.0f, frame.y + 12 + dock - Canvas::Height());
      if (jump_to_end_ || frame.stick_to_end) scroll = max_scroll;
      jump_to_end_ = false;
      scroll = std::clamp(scroll, 0.0f, max_scroll);
      if (focus >= static_cast<int>(hits.size())) focus = static_cast<int>(hits.size()) - 1;
      if (focus < 0) {
        for (size_t i = 0; i < hits.size(); ++i) {
          focus = i;
          if (!hits[i].navigation) break;
        }
      }
      if (keys && focus >= 0) {
        const Hit& hit = hits[focus];
        (hit.fixed ? next->fixed : next->body).Outline(hit.rect, hit.radius, 4, kText);
      }
      stick = frame.stick_to_end;
      scene = std::move(next);
    }
    Canvas overlay;
    if (pressed >= 0 && !dragging) {
      const Hit& hit = hits[pressed];
      overlay.Round({ hit.rect.x, hit.rect.y - (hit.fixed ? 0 : scroll), hit.rect.w, hit.rect.h },
                    hit.radius, Color{ kText.r, kText.g, kText.b, 36 });
    }
    Present(scene, scroll, std::move(overlay));
    rebuild = true;

    auto event = ui->WaitInputEvent();
    if (event.type() == RecoveryUI::EventType::EXTRA &&
        event.key() == static_cast<int>(RecoveryUI::KeyError::INTERRUPTED)) {
      Leave(Device::KEY_INTERRUPTED);
      break;
    }

    if (event.type() == RecoveryUI::EventType::KEY && event.key() != KEY_REFRESH) {
      toast_.clear();
      if ((event.key() == KEY_VOLUMEUP && ui->IsKeyPressed(KEY_VOLUMEDOWN)) ||
          (event.key() == KEY_VOLUMEDOWN && ui->IsKeyPressed(KEY_VOLUMEUP))) {
        Screenshot();
        continue;
      }
      int action = device->HandleMenuKey(event.key(), true);
      int step = 0;
      if (action == Device::kHighlightUp) step = -1;
      if (action == Device::kHighlightDown) step = 1;
      if (action == Device::kGoBack || action == Device::kGoHome) Back();
      if (action == Device::kDoSideload) {
        sideload_started_ = true;
        open = false;
      }
      float view = Canvas::Height() - top - dock;
      if (step && scroll_keys) {
        scroll = std::clamp(scroll + step * view / 2, 0.0f, max_scroll);
      } else if (step && !hits.empty()) {
        if (keys) focus = (focus + step + hits.size()) % hits.size();
        keys = true;
        const Hit& hit = hits[focus];
        if (!hit.fixed) {
          float low = hit.rect.y + hit.rect.h + dock + 8 - Canvas::Height();
          scroll = std::clamp(scroll, low, std::max(low, hit.rect.y - top - 8));
        }
      }
      if (action == Device::kInvokeItem) {
        if (scroll_keys) {
          Back();
        } else if (!keys) {
          keys = true;
        } else if (focus >= 0) {
          invoke(focus, true);
        }
      }
      continue;
    }

    Touch touch;
    bool touched = false;
    rebuild = stick;
    while (open && !leave_ && NextTouch(&touch)) {
      touched = true;
      if (draw && touch.y > top) {
        toast_.clear();
        keys = false;
        if (down || touch.phase == RecoveryUI::TouchPhase::DOWN) {
          down = touch.phase != RecoveryUI::TouchPhase::UP;
          draw(touch.x, touch.y, !down);
        }
        rebuild = true;
        continue;
      }
      if (touch.phase == RecoveryUI::TouchPhase::DOWN) {
        toast_.clear();
        down = true;
        dragging = false;
        rebuild |= keys;
        keys = false;
        down_x = touch.x;
        down_y = touch.y;
        start_scroll = scroll;
        panning = pan && pan_area.Contains(touch.x, touch.y);
        last_y = touch.y;
        pressed = find(touch.x, touch.y);
        if (pressed >= 0 && hits[pressed].hold_ms) invoke(pressed, false);
      } else if (!down) {
        continue;
      } else if (touch.phase == RecoveryUI::TouchPhase::MOVE) {
        if (fabsf(touch.y - down_y) > 12) dragging = true;
        if (dragging && panning) {
          pan(touch.y - last_y);
          rebuild = true;
          last_y = touch.y;
        } else if (dragging) {
          scroll = std::clamp(start_scroll + down_y - touch.y, 0.0f, max_scroll);
        }
      } else {
        down = false;
        int index = pressed;
        pressed = -1;
        if (!dragging && index >= 0 && index == find(touch.x, touch.y)) invoke(index, false);
      }
    }
    if (!touched) {
      ForgetStorage();
      rebuild = true;
    }
  }
  pages_.pop_back();
}

bool App::Confirm(const std::string& title, const std::string& body, const std::string& button,
                  Icon icon, const Tone& tone, Shape shape) {
  bool confirmed = false;
  Show([&](Frame& frame) {
    frame.Hero(shape, tone, icon, title, body);
    frame.Dock(tone, { { "Cancel", [this] { Back(); } },
                       { button, [&] {
                          confirmed = true;
                          Back();
                        }, true, true, kHoldMs } });
  });
  return confirmed;
}

void App::Message(Shape shape, const Tone& tone, Icon icon, const std::string& title,
                  const std::string& body) {
  Show([&](Frame& frame) {
    frame.Hero(shape, tone, icon, title, body);
    frame.Dock(tone, { { "Done", [this] { Back(); }, true } });
  });
}

size_t App::Menu(const std::vector<std::string>& headers,
                 const std::vector<std::string>& items) {
  auto shortest = std::min_element(headers.begin(), headers.end(), [](const auto& a, const auto& b) {
    return a.size() < b.size();
  });
  std::string title = shortest == headers.end() ? "" : *shortest;
  std::string body;
  for (auto it = headers.begin(); it != headers.end(); ++it) {
    if (it != shortest) body += *it + " ";
  }
  std::optional<size_t> chosen;
  sideload_started_ = false;
  Show([&](Frame& frame) {
    std::vector<Item> choices;
    for (size_t i = 0; i < items.size(); ++i) {
      choices.push_back({ Icon::kChevronRight, android::base::Trim(items[i]), "", [&, i] {
                           chosen = i;
                           *pages_.back() = false;
                         } });
    }
    frame.Hero(Shape::kClover, kAdvanced, Icon::kBuild, title, body,
               items.size() * 67.0f + 20 - kDockHeight);
    frame.List(kAdvanced, choices);
  });
  if (ui->IsKeyInterrupted()) return static_cast<size_t>(RecoveryUI::KeyError::INTERRUPTED);
  if (chosen) return *chosen;
  return sideload_started_ ? Device::kDoSideload : Device::kGoBack;
}

void App::View(const std::string& title, const std::string& content, std::function<void()> save) {
  std::vector<std::string> lines;
  auto all = android::base::Split(content, "\n");
  size_t first = all.size() > 600 ? all.size() - 600 : 0;
  float width = std::min(Canvas::Width(), 520.0f) - 60;
  size_t fit = std::max<size_t>(1, width / Canvas::Measure("m", 12, Font::kMono));
  for (size_t i = first; i < all.size(); ++i) {
    std::string line = all[i];
    do {
      lines.push_back(line.substr(0, fit));
      line.erase(0, std::min(fit, line.size()));
    } while (!line.empty());
  }
  Show([&](Frame& frame) {
    frame.Header(kTerminal, title, "Newest at the bottom", Icon::kDescription, Shape::kFlower);
    frame.canvas.Round({ frame.left, frame.y, frame.width, lines.size() * 19.0f + 28 }, 24, kSurface);
    float y = frame.y + 14;
    for (const auto& line : lines) {
      frame.canvas.Text(frame.left + 16, y, line, 12, kDim, Font::kMono);
      y += 19;
    }
    frame.y = y + 14;
    frame.scroll_keys = true;
    std::vector<DockButton> buttons{ { "Go to end", [this] { jump_to_end_ = true; } } };
    if (save) buttons.push_back({ "Save", save, true });
    frame.Dock(kTerminal, buttons);
  });
}

std::optional<Storage> App::CurrentStorage() {
  auto all = Storages();
  for (const auto& storage : all) {
    if (storage.path == storage_path_) return storage;
  }
  if (all.empty()) return std::nullopt;
  storage_path_ = all.front().path;
  return all.front();
}

void App::PickStorage() {
  Show([&](Frame& frame) {
    auto current = CurrentStorage();
    frame.Header(kMount, "Storage", "Used by Install, Files and Back up", Icon::kSdCard,
                 Shape::kScallop);
    std::vector<Item> items;
    for (const auto& storage : Storages()) {
      struct statvfs info;
      std::string space;
      if (statvfs(storage.path.c_str(), &info) == 0) {
        space = HumanSize(static_cast<uint64_t>(info.f_bavail) * info.f_frsize) + " free";
      }
      Icon icon = storage.path == "/tmp"                                   ? Icon::kTimer
                  : android::base::StartsWith(storage.path, "/data/media") ? Icon::kSmartphone
                                                                           : Icon::kUsb;
      items.push_back({ icon, storage.label, space,
                        [this, path = storage.path] { SelectStorage(path); },
                        current && current->path == storage.path });
    }
    frame.List(kMount, items);
    if (!DataReadable()) {
      Item item{ DataLocked() ? Icon::kLock : Icon::kWarning, "Internal storage",
                 DataLocked() ? "Locked. Tap to unlock" : DataHint(), [this] { ExplainData(*this); } };
      item.tone = &kInstall;
      frame.List(kMount, { item });
    }
  });
}

void App::Home(Frame& frame) {
  Canvas& bar = frame.scene.fixed;
  frame.top = 206;
  bar.Round({ 0, 0, Canvas::Width(), frame.top }, 0, 40, kInstall.container);
  frame.scene.status = kInstall.on_container;
  bar.Text(frame.left + 4, 52, "Recovery", 34, kInstall.on_container, Font::kTitle);
  Rect tune{ frame.left + frame.width - 52, 48, 48, 48 };
  bar.Round(tune, 24, kInstall.glass);
  bar.DrawIcon(Icon::kTune, tune.x + 24, tune.y + 24, 24, kInstall.on_container);

  std::string line = android::base::GetProperty("ro.product.model", "Android");
  std::string slot = android::base::GetProperty("ro.boot.slot_suffix", "");
  if (slot.size() == 2) line += std::string(", slot ") + static_cast<char>(toupper(slot[1]));
  bar.Text(frame.left + 5, 98, Canvas::Fit(line, frame.width - 70, 14), 14, kInstall.on_container);

  Rect storage{ frame.left + 4, 124, frame.width - 8, 66 };
  bar.Round(storage, 24, kInstall.glass);
  float text = storage.x + 52;
  if (DataReadable()) {
    struct statvfs info;
    uint64_t total = 0, free = 0;
    if (statvfs("/data", &info) == 0) {
      total = static_cast<uint64_t>(info.f_blocks) * info.f_frsize;
      free = static_cast<uint64_t>(info.f_bavail) * info.f_frsize;
    }
    std::string state = DataReadOnly() ? "Read only" : "Editable";
    float right = Canvas::Measure(state, 13, Font::kBold);
    bar.DrawIcon(Icon::kLockOpen, storage.x + 28, storage.y + 33, 26, kInstall.on_container);
    float wide = storage.w - 52 - right - 28;
    bar.Text(text, storage.y + 14,
             Canvas::Fit(HumanSize(free) + " free of " + HumanSize(total), wide, 15, Font::kBold), 15,
             kInstall.on_container, Font::kBold);
    bar.Round({ text, storage.y + 42, wide, 8 }, 4, kInstall.track);
    if (total) {
      bar.Round({ text, storage.y + 42, std::max(8.0f, wide * (total - free) / total), 8 }, 4,
                kInstall.accent);
    }
    bar.Text(storage.x + storage.w - 14 - right, storage.y + 25, state, 13, kInstall.on_container,
             Font::kBold);
    frame.Add(storage, 24, [this] { MountPage(*this); }, true, true);
  } else {
    bool locked = DataLocked();
    std::string button = locked ? "Unlock" : "Details";
    float right = Canvas::Measure(button, 15, Font::kBold);
    bar.DrawIcon(locked ? Icon::kLock : Icon::kWarning, storage.x + 28, storage.y + 33, 26,
                 kInstall.on_container);
    std::string title = DataState();
    title[0] = toupper(title[0]);
    bar.Text(text, storage.y + 13, locked ? "Storage is locked" : title, 15, kInstall.on_container,
             Font::kBold);
    bar.Text(text, storage.y + 36, "USB and sideload still work", 13, kInstall.on_container);
    bar.Text(storage.x + storage.w - 14 - right, storage.y + 24, button, 15, kInstall.on_container,
             Font::kBold);
    frame.Add(storage, 24, [this] { ExplainData(*this); }, true, true);
  }
  frame.Add(tune, 24, [this] { SettingsPage(*this); }, true, true);

  struct Tile {
    const char* title;
    const char* subtitle;
    Icon icon;
    Shape shape;
    const Tone& tone;
    void (*page)(App&);
    bool shown;
  };
  const Tile tiles[] = {
    { "Wipe", "Cache or data", Icon::kDeleteSweep, Shape::kTriangle, kWipe, WipePage, true },
    { "Back up", "Save partitions", Icon::kBackup, Shape::kClover, kBackup, BackupPage, trusted },
    { "Restore", "From a backup", Icon::kRestore, Shape::kFlower, kRestore, RestorePage, trusted },
    { "Files", "Copy, move, delete", Icon::kFolderOpen, Shape::kCookie, kFiles, FilesPage, trusted },
  };
  const Tile chips[] = {
    { "Terminal", "", Icon::kTerminal, Shape::kFlower, kTerminal, TerminalPage, trusted },
    { "Mount", "", Icon::kHardDrive, Shape::kScallop, kMount, MountPage, true },
    { "Advanced", "", Icon::kBuild, Shape::kClover, kAdvanced, AdvancedPage, true },
    { "Settings", "", Icon::kTune, Shape::kFlower, kSettings, SettingsPage, true },
  };

  frame.y = frame.top + 12;
  Rect install{ frame.left, frame.y, frame.width, 104 };
  frame.canvas.Round(install, 36, kInstall.accent);
  frame.canvas.DrawShape(Shape::kSunny, install.x + 53, install.y + 52, 70, kInstall.on_accent);
  frame.canvas.DrawIcon(Icon::kBolt, install.x + 53, install.y + 52, 38, kInstall.accent);
  frame.canvas.Text(install.x + 104, install.y + 25, "Install", 27, kInstall.on_accent, Font::kTitle);
  frame.canvas.Text(install.x + 105, install.y + 61, "Zips and images", 14, kInstall.on_accent);
  frame.Add(install, 36, [this] { InstallPage(*this); });
  frame.y += 112;

  float half = (frame.width - 8) / 2;
  int column = 0;
  auto next = [&](float height) {
    if (++column == 2) {
      frame.y += height + 8;
      column = 0;
    }
  };
  for (const Tile& tile : tiles) {
    if (!tile.shown) continue;
    Rect rect{ frame.left + column * (half + 8), frame.y, half, 106 };
    frame.canvas.Round(rect, 28, tile.tone.container);
    frame.canvas.DrawShape(tile.shape, rect.x + 35, rect.y + 34, 42, tile.tone.accent);
    frame.canvas.DrawIcon(tile.icon, rect.x + 35, rect.y + 34, 21, tile.tone.on_accent);
    frame.canvas.Text(rect.x + 14, rect.y + 58, tile.title, 19, tile.tone.on_container, Font::kBold);
    frame.canvas.Text(rect.x + 14, rect.y + 82, Canvas::Fit(tile.subtitle, half - 24, 13), 13,
                      tile.tone.on_container);
    frame.Add(rect, 28, [this, page = tile.page] { page(*this); });
    next(106);
  }
  for (const Tile& tile : chips) {
    if (!tile.shown) continue;
    if (column == 1 && &tile == chips) next(106);
    Rect rect{ frame.left + column * (half + 8), frame.y, half, 60 };
    frame.canvas.Round(rect, 22, kSurface);
    frame.canvas.DrawIcon(tile.icon, rect.x + 27, rect.y + 30, 26, tile.tone.accent);
    frame.canvas.Text(rect.x + 52, rect.y + 20, tile.title, 16, kText, Font::kBold);
    frame.Add(rect, 22, [this, page = tile.page] { page(*this); });
    next(60);
  }
  if (column) frame.y += 68;
  frame.Dock(kInstall, { { "More", [this] { RebootPage(*this); } },
                         { "Restart system", [this] { Leave(Device::REBOOT); }, true } });
}

std::optional<Device::BuiltinAction> App::Run() {
  static bool asked = false;
  if (!asked && trusted && DecryptSupported() && DataLocked()) {
    asked = true;
    bool open = true;
    pages_.push_back(&open);
    UnlockData(*this);
    pages_.pop_back();
  }
  Show([this](Frame& frame) { Home(frame); });
  if (classic_) return std::nullopt;
  return leave_.value_or(Device::NO_ACTION);
}

std::optional<Device::BuiltinAction> Run(Device* device, bool* save_log) {
  ScreenRecoveryUI* ui = device->GetUI()->AsScreen();
  if (!ui || !ui->IsTextVisible() || !Canvas::LoadAssets()) return std::nullopt;
  App app(device, ui, save_log);
  return app.Run();
}

}  // namespace lightning

// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"
#include "decrypt.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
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

}  // namespace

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
  }
}

void Settings::Save() const {
  if (!HasCache() || ensure_path_mounted(kSettingsFile) != 0) return;
  std::string content = android::base::StringPrintf(
      "vibrate=%d\ncheck_signature=%d\nbrightness=%d\ntimezone=%d\ntimeout=%d\n", vibrate,
      check_signature, brightness, timezone, timeout);
  if (!android::base::WriteStringToFile(content, kSettingsFile)) {
    PLOG(WARNING) << "Failed to save " << kSettingsFile;
  }
}

Frame::Frame(App& app, Canvas& canvas, std::vector<Hit>& hits)
    : app(app), canvas(canvas), hits_(hits) {
  float column = std::min(Canvas::Width(), 520.0f);
  left = (Canvas::Width() - column) / 2 + 16;
  width = column - 32;
}

void Frame::Add(const Rect& rect, float radius, std::function<void()> action, bool swipe,
                bool navigation) {
  hits_.push_back({ rect, radius, std::move(action), swipe, navigation });
}

void Frame::Header(const Tone& tone, const std::string& title, const std::string& subtitle,
                   Icon icon) {
  canvas.Round({ 0, 0, Canvas::Width(), 208 }, 0, 40, tone.container);
  Rect back{ left, 50, 48, 48 };
  canvas.Round(back, 24, Rgb(0x000000, 68));
  canvas.DrawIcon(Icon::kArrowBack, back.x + 24, back.y + 24, 24, kWhite);
  App* owner = &app;
  Add(back, 24, [owner] { owner->Back(); }, false, true);
  canvas.DrawShape(Shape::kCookie, left + width - 30, 74, 60, tone.accent);
  canvas.DrawIcon(icon, left + width - 30, 74, 30, tone.on_accent);
  canvas.Text(left + 2, 118, Canvas::Fit(title, width, 34, Font::kBold), 34, kWhite, Font::kBold);
  canvas.Text(left + 2, 166, Canvas::Fit(subtitle, width, 14), 14, Rgb(0xffffff, 200));
  y = 218;
}

void Frame::List(const Tone& tone, const std::vector<Item>& items) {
  for (size_t i = 0; i < items.size(); ++i) {
    const Item& item = items[i];
    Rect rect{ left, y, width, 66 };
    canvas.Round(rect, i == 0 ? 28 : 8, i + 1 == items.size() ? 28 : 8, kSurface);
    canvas.Round({ left + 14, y + 12, 42, 42 }, 14, tone.container);
    canvas.DrawIcon(item.icon, left + 35, y + 33, 22, tone.accent);
    float text_width = width - 70 - 52;
    float title_y = item.subtitle.empty() ? y + 23 : y + 13;
    canvas.Text(left + 70, title_y, Canvas::Fit(item.title, text_width, 16, Font::kBold), 16, kText,
                Font::kBold);
    if (!item.subtitle.empty()) {
      canvas.Text(left + 70, y + 35, Canvas::Fit(item.subtitle, text_width, 13), 13, kDim);
    }
    float cx = left + width - 28;
    if (item.action) Add({ rect.x, rect.y, item.end_action ? width - 56 : width, 66 }, 8,
                         item.action);
    if (item.checked) {
      if (*item.checked) {
        canvas.Round({ cx - 14, y + 19, 28, 28 }, 10, tone.accent);
        canvas.DrawIcon(Icon::kCheck, cx, y + 33, 20, kBackground);
      } else {
        canvas.Round({ cx - 14, y + 19, 28, 28 }, 14, Rgb(0x8e9099));
        canvas.Round({ cx - 12, y + 21, 24, 24 }, 12, kSurface);
      }
    } else if (!item.end.empty()) {
      canvas.TextCentered(cx, y + 20, item.end, 20, tone.accent, Font::kBold);
    } else if (item.action) {
      canvas.DrawIcon(Icon::kChevronRight, cx, y + 33, 22, kDim);
    }
    if (item.end_action) Add({ left + width - 56, y, 56, 66 }, 28, item.end_action);
    y += 69;
  }
  y += 7;
}

void Frame::Button(const std::string& label, Icon icon, Color container, Color content,
                   std::function<void()> action, bool swipe) {
  Rect rect{ left, y, width, 64 };
  canvas.Round(rect, 32, container);
  float size = 17;
  float text = Canvas::Measure(label, size, Font::kBold);
  if (text > width - 70) size *= (width - 70) / text;
  text = Canvas::Measure(label, size, Font::kBold);
  float x = left + (width - text - 34) / 2;
  canvas.DrawIcon(icon, x + 12, y + 32, 24, content);
  canvas.Text(x + 34, y + 32 - size * 0.65f, label, size, content, Font::kBold);
  Add(rect, 32, std::move(action), swipe);
  y += 74;
}

void Frame::Hero(Shape shape, const Tone& tone, Icon icon, const std::string& title,
                 const std::string& body) {
  float cx = left + width / 2;
  canvas.DrawShape(shape, cx, y + 110, 140, tone.accent);
  canvas.DrawIcon(icon, cx, y + 110, 70, tone.on_accent);
  y += 200;
  for (const auto& line : Canvas::Wrap(title, width, 30, Font::kBold)) {
    canvas.TextCentered(cx, y, line, 30, kText, Font::kBold);
    y += 38;
  }
  y += 8;
  for (const auto& line : Canvas::Wrap(body, std::min(width, 310.0f), 15)) {
    canvas.TextCentered(cx, y, line, 15, kDim);
    y += 22;
  }
  y += 12;
}

void Frame::Label(const std::string& text) {
  canvas.Text(left + 8, y + 6, text, 12, kDim, Font::kBold);
  y += 28;
}

void Frame::Actions(
    const std::vector<std::pair<Icon, std::pair<std::string, std::function<void()>>>>& actions) {
  float cell = (width - 6 * (actions.size() - 1)) / actions.size();
  float x = left;
  for (const auto& [icon, entry] : actions) {
    Rect rect{ x, y, cell, 64 };
    canvas.Round(rect, 24, kHigh);
    canvas.DrawIcon(icon, x + cell / 2, y + 24, 22, kText);
    canvas.TextCentered(x + cell / 2, y + 38, entry.first, 12, kText, Font::kBold);
    Add(rect, 24, entry.second);
    x += cell + 6;
  }
  y += 74;
}

void Frame::Bottom(float height) {
  y = std::max(y, Canvas::Height() - height - 16);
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

void App::Present(Canvas canvas, float scroll) {
  Present(std::make_shared<const Canvas>(std::move(canvas)), scroll);
}

void App::Present(std::shared_ptr<const Canvas> scene, float scroll) {
  bool usb = ui->IsUsbConnected();
  ui->SetPainter([scene, scroll, usb](const ScreenRecoveryUI::Live& live) {
    Canvas::Clear(kBackground);
    scene->Replay(scroll);

    time_t now = time(nullptr);
    tm local;
    localtime_r(&now, &local);
    char clock[8];
    strftime(clock, sizeof(clock), "%H:%M", &local);
    Canvas status;
    float right = (Canvas::Width() + std::min(Canvas::Width(), 520.0f)) / 2;
    status.Text(24, 14, clock, 13, kText, Font::kBold);
    std::string battery = std::to_string(live.battery) + "%";
    float x = right - 24 - Canvas::Measure(battery, 13, Font::kBold);
    status.Text(x, 14, battery, 13, live.charging ? Rgb(0x8fd98c) : kText, Font::kBold);
    status.DrawIcon(Icon::kBattery5Bar, x - 10, 23, 16, kText);
    if (usb) status.DrawIcon(Icon::kUsb, x - 32, 23, 16, kText);
    status.Replay(scroll);
  });
}

void App::ResetInput() {
  ForgetStorage();
  ui->FlushKeys();
  std::lock_guard<std::mutex> lock(touch_mutex_);
  touches_.clear();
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
  std::vector<Hit> hits;
  Rect pan_area{};
  std::function<void(float)> pan;
  bool panning = false;
  float last_y = 0;
  bool rebuild = true;
  bool stick = false;
  std::shared_ptr<const Canvas> scene;

  auto invoke = [&](int index) {
    focus = index;
    auto action = hits[index].action;
    Buzz();
    action();
    ResetInput();
    down = false;
    rebuild = true;
  };
  auto find = [&](float x, float y) {
    for (size_t i = 0; i < hits.size(); ++i) {
      if (hits[i].rect.Contains(x, y)) return static_cast<int>(i);
    }
    return -1;
  };

  while (open && !leave_) {
    if (rebuild) {
      hits.clear();
      Canvas canvas;
      Frame frame(*this, canvas, hits);
      build(frame);
      scroll_keys = frame.scroll_keys;
      pan_area = frame.pan_area;
      pan = frame.pan;
      max_scroll = std::max(0.0f, frame.y + 20 - Canvas::Height());
      scroll = std::clamp(scroll, 0.0f, max_scroll);
      if (frame.stick_to_end) scroll = max_scroll;
      if (focus >= static_cast<int>(hits.size())) focus = static_cast<int>(hits.size()) - 1;
      if (focus < 0) {
        for (size_t i = 0; i < hits.size(); ++i) {
          focus = i;
          if (!hits[i].navigation) break;
        }
        for (size_t i = 0; i < hits.size(); ++i) {
          if (hits[i].swipe) focus = i;
        }
      }
      if (keys && focus >= 0) {
        const Hit& hit = hits[focus];
        canvas.Outline(hit.rect, hit.radius, 3, kWhite);
      }
      stick = frame.stick_to_end;
      scene = std::make_shared<const Canvas>(std::move(canvas));
    }
    Present(scene, scroll);
    rebuild = true;

    auto event = ui->WaitInputEvent();
    if (event.type() == RecoveryUI::EventType::EXTRA &&
        event.key() == static_cast<int>(RecoveryUI::KeyError::INTERRUPTED)) {
      Leave(Device::KEY_INTERRUPTED);
      break;
    }

    if (event.type() == RecoveryUI::EventType::KEY && event.key() != KEY_REFRESH) {
      int action = device->HandleMenuKey(event.key(), true);
      int step = 0;
      if (action == Device::kHighlightUp) step = -1;
      if (action == Device::kHighlightDown) step = 1;
      if (action == Device::kGoBack || action == Device::kGoHome) Back();
      if (action == Device::kDoSideload) {
        sideload_started_ = true;
        open = false;
      }
      if (step && scroll_keys) {
        scroll = std::clamp(scroll + step * Canvas::Height() / 2, 0.0f, max_scroll);
      } else if (step && !hits.empty()) {
        if (keys) focus = (focus + step + hits.size()) % hits.size();
        keys = true;
        const Rect& rect = hits[focus].rect;
        if (rect.y < scroll + 40) scroll = rect.y - 40;
        if (rect.y + rect.h > scroll + Canvas::Height() - 8) {
          scroll = rect.y + rect.h - Canvas::Height() + 8;
        }
      }
      if (action == Device::kInvokeItem) {
        if (scroll_keys) {
          Back();
        } else if (!keys) {
          keys = true;
        } else if (focus >= 0) {
          invoke(focus);
        }
      }
      continue;
    }

    Touch touch;
    bool touched = false;
    rebuild = stick;
    while (open && !leave_ && NextTouch(&touch)) {
      touched = true;
      if (touch.phase == RecoveryUI::TouchPhase::DOWN) {
        down = true;
        dragging = false;
        rebuild |= keys;
        keys = false;
        down_x = touch.x;
        down_y = touch.y;
        start_scroll = scroll;
        panning = pan && pan_area.Contains(touch.x, touch.y + scroll);
        last_y = touch.y;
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
        if (dragging) continue;
        int index = find(down_x, down_y + start_scroll);
        if (index < 0) continue;
        if (hits[index].swipe) {
          if (touch.x - down_x > hits[index].rect.w / 2) invoke(index);
        } else if (index == find(touch.x, touch.y + scroll)) {
          invoke(index);
        }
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
                  Icon icon) {
  constexpr int kHoldMs = 3000;
  constexpr int kStepMs = 50;
  ResetInput();
  int focus = 0;
  int held = 0;
  bool touching = false;
  std::optional<std::chrono::steady_clock::time_point> since;
  while (!leave_) {
    std::vector<Hit> hits;
    Canvas canvas;
    Frame frame(*this, canvas, hits);
    frame.y = 70;
    frame.Hero(Shape::kGem, kWipe, icon, title, body);
    frame.Bottom(138);
    Rect hold{ frame.left, frame.y, frame.width, 64 };
    Rect cancel{ frame.left, frame.y + 74, frame.width, 60 };
    canvas.Round(hold, 32, kWipe.container);
    if (held) {
      canvas.Round({ hold.x, hold.y, std::max(64.0f, hold.w * held / kHoldMs), 64 }, 32,
                   kWipe.accent);
    }
    canvas.TextCentered(hold.x + hold.w / 2, hold.y + 21, Canvas::Fit(button, hold.w - 32, 16), 16,
                        kWhite, Font::kBold);
    canvas.Round(cancel, 30, kHigh);
    canvas.TextCentered(cancel.x + cancel.w / 2, cancel.y + 19, "Cancel", 16, kText, Font::kBold);
    canvas.Outline(focus == 0 ? hold : cancel, 32, 3, kWhite);
    Present(std::move(canvas), 0);

    RecoveryUI::InputEvent event;
    while (ui->PollInput(&event)) {
      if (event.type() == RecoveryUI::EventType::EXTRA) {
        if (event.key() == static_cast<int>(RecoveryUI::KeyError::INTERRUPTED)) {
          Leave(Device::KEY_INTERRUPTED);
          return false;
        }
        continue;
      }
      if (event.type() != RecoveryUI::EventType::KEY || event.key() == KEY_REFRESH) continue;
      since.reset();
      int action = device->HandleMenuKey(event.key(), true);
      if (action == Device::kHighlightUp || action == Device::kHighlightDown) focus = !focus;
      if (action == Device::kGoBack || action == Device::kGoHome ||
          (action == Device::kInvokeItem && focus == 1)) {
        ResetInput();
        return false;
      }
    }
    Touch touch;
    while (NextTouch(&touch)) {
      if (touch.phase == RecoveryUI::TouchPhase::DOWN) {
        touching = hold.Contains(touch.x, touch.y);
        if (cancel.Contains(touch.x, touch.y)) {
          ResetInput();
          return false;
        }
      } else if (touch.phase == RecoveryUI::TouchPhase::UP || !hold.Contains(touch.x, touch.y)) {
        touching = false;
        since.reset();
      }
    }

    bool pressing =
        touching || (focus == 0 && (ui->IsKeyPressed(KEY_POWER) || ui->IsKeyPressed(KEY_ENTER)));
    auto now = std::chrono::steady_clock::now();
    if (!pressing) {
      since.reset();
    } else if (!since) {
      since = now;
    }
    held = since ? static_cast<int>((now - *since) / std::chrono::milliseconds(1)) : 0;
    if (held >= kHoldMs) {
      Buzz();
      while (ui->IsKeyPressed(KEY_POWER) || ui->IsKeyPressed(KEY_ENTER)) usleep(kStepMs * 1000);
      usleep(100 * 1000);
      ResetInput();
      return true;
    }
    usleep(kStepMs * 1000);
  }
  return false;
}

void App::Message(Shape shape, const Tone& tone, Icon icon, const std::string& title,
                  const std::string& body) {
  Show([&](Frame& frame) {
    frame.y = 70;
    frame.Hero(shape, tone, icon, title, body);
    frame.Bottom(74);
    frame.Button("OK", Icon::kCheck, tone.accent, tone.on_accent, [this] { Back(); });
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
    frame.y = 70;
    frame.Hero(Shape::kGem, kAdvanced, Icon::kBuild, title, body);
    frame.Bottom(items.size() * 74);
    for (size_t i = 0; i < items.size(); ++i) {
      frame.Button(android::base::Trim(items[i]), Icon::kChevronRight, kHigh, kText, [&, i] {
        chosen = i;
        *pages_.back() = false;
      });
    }
  });
  if (ui->IsKeyInterrupted()) return static_cast<size_t>(RecoveryUI::KeyError::INTERRUPTED);
  if (chosen) return *chosen;
  return sideload_started_ ? Device::kDoSideload : Device::kGoBack;
}

void App::View(const std::string& title, const std::string& content) {
  std::vector<std::string> lines;
  auto all = android::base::Split(content, "\n");
  size_t first = all.size() > 600 ? all.size() - 600 : 0;
  float width = std::min(Canvas::Width(), 520.0f) - 56;
  for (size_t i = first; i < all.size(); ++i) {
    std::string line = all[i];
    do {
      size_t fit = std::max<size_t>(1, width / Canvas::Measure("m", 11, Font::kMono));
      lines.push_back(line.substr(0, fit));
      line.erase(0, std::min(fit, line.size()));
    } while (!line.empty());
  }
  Show([&](Frame& frame) {
    frame.Header(kAdvanced, title, "Swipe or use volume keys to scroll", Icon::kDescription);
    frame.canvas.Round({ frame.left, frame.y, frame.width, lines.size() * 17.0f + 24 }, 24, kBlack);
    float y = frame.y + 12;
    for (const auto& line : lines) {
      frame.canvas.Text(frame.left + 12, y, line, 11, Rgb(0xd7e2ff), Font::kMono);
      y += 17;
    }
    frame.y = y + 12;
    frame.scroll_keys = true;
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
  auto all = Storages();
  Show([&](Frame& frame) {
    frame.Header(kMount, "Storage", DataState(), Icon::kSdCard);
    std::vector<Item> items;
    for (const auto& storage : all) {
      items.push_back({ Icon::kSdCard, storage.label, storage.path,
                        [this, path = storage.path] {
                          SelectStorage(path);
                          Back();
                        } });
    }
    frame.List(kMount, items);
  });
}

void App::Home(Frame& frame) {
  frame.canvas.DrawIcon(Icon::kBolt, frame.left + 14, 64, 16, kInstall.accent);
  frame.canvas.Text(frame.left + 26, 56, "LIGHTNING", 12, kDim, Font::kBold);
  frame.canvas.Text(frame.left + 4, 74, "Recovery", 44, kText, Font::kBold);
  std::string line = android::base::GetProperty("ro.product.model", "Android");
  std::string slot = android::base::GetProperty("ro.boot.slot_suffix", "");
  if (slot.size() == 2) line += std::string(" - slot ") + static_cast<char>(toupper(slot[1]));
  line += " - " + DataState();
  if (!DataReadable()) {
    line += " - tap to open";
    frame.Add({ frame.left, 122, frame.width, 36 }, 12, [this] { ExplainData(*this); }, false, true);
  }
  frame.canvas.Text(frame.left + 6, 132, Canvas::Fit(line, frame.width - 12, 13), 13, kDim);

  struct Tile {
    const char* title;
    const char* subtitle;
    Icon icon;
    Tone tone;
    int size;
    void (*page)(App&);
    bool shown;
  };
  const std::vector<Tile> tiles = {
    { "Install", "Zip or image", Icon::kSystemUpdateAlt, kInstall, 2, InstallPage, true },
    { "Wipe", "Cache, data", Icon::kDeleteSweep, kWipe, 0, WipePage, true },
    { "Backup", "Save partitions", Icon::kBackup, kBackup, 0, BackupPage, trusted },
    { "Restore", "From a backup", Icon::kRestore, kRestore, 0, RestorePage, trusted },
    { "Files", "Browse, delete", Icon::kFolderOpen, kFiles, 0, FilesPage, trusted },
    { "Terminal", "Root shell", Icon::kTerminal, kTerminal, 0, TerminalPage, trusted },
    { "Mount", "Partitions, storage", Icon::kHardDrive, kMount, 0, MountPage, true },
    { "Reboot", "System, fastboot", Icon::kRestartAlt, kReboot, 0, RebootPage, true },
    { "Advanced", "Sideload, logs", Icon::kBuild, kAdvanced, 0, AdvancedPage, true },
    { "Settings", "Time, vibration, screen", Icon::kTune, kSettings, 1, SettingsPage, true },
  };

  float y = 162;
  float half = (frame.width - 8) / 2;
  int column = 0;
  for (const Tile& tile : tiles) {
    if (!tile.shown) continue;
    if (tile.size && column) {
      y += 110;
      column = 0;
    }
    auto open = [this, page = tile.page] { page(*this); };
    if (tile.size) {
      float height = tile.size == 2 ? 88 : 64;
      float shape = tile.size == 2 ? 56 : 44;
      Rect rect{ frame.left, y, frame.width, height };
      frame.canvas.Round(rect, height / 2, tile.tone.container);
      float cx = rect.x + 20 + shape / 2;
      frame.canvas.DrawShape(Shape::kCookie, cx, y + height / 2, shape, tile.tone.accent);
      frame.canvas.DrawIcon(tile.icon, cx, y + height / 2, shape / 2, tile.tone.on_accent);
      float x = rect.x + 36 + shape;
      frame.canvas.Text(x, y + height / 2 - 22, tile.title, 19, kWhite, Font::kBold);
      frame.canvas.Text(x, y + height / 2 + 4, tile.subtitle, 13, Rgb(0xffffff, 200));
      frame.Add(rect, height / 2, open);
      y += height + 8;
    } else {
      Rect rect{ frame.left + column * (half + 8), y, half, 102 };
      frame.canvas.Round(rect, 30, tile.tone.container);
      frame.canvas.DrawShape(Shape::kCookie, rect.x + 34, y + 32, 40, tile.tone.accent);
      frame.canvas.DrawIcon(tile.icon, rect.x + 34, y + 32, 20, tile.tone.on_accent);
      frame.canvas.Text(rect.x + 16, y + 56, tile.title, 16, kWhite, Font::kBold);
      frame.canvas.Text(rect.x + 16, y + 77, Canvas::Fit(tile.subtitle, half - 24, 13), 13,
                        Rgb(0xffffff, 200));
      frame.Add(rect, 30, open);
      if (++column == 2) {
        y += 110;
        column = 0;
      }
    }
  }
  if (column) y += 110;
  frame.y = y;
}

std::optional<Device::BuiltinAction> App::Run() {
  static bool asked = false;
  if (!asked && trusted && DecryptSupported() && DataState() == "data encrypted") {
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

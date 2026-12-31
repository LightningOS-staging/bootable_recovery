// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include <algorithm>
#include <chrono>
#include <future>
#include <memory>
#include <numeric>
#include <thread>

#include "app.h"
#include "decrypt.h"

namespace lightning {

namespace {

constexpr size_t kMinimumLength = 4;

bool g_stuck = false;

std::string Limited(std::function<std::string()> work) {
  const char* message = "The key services stopped answering. Reboot recovery and try again.";
  if (g_stuck) return message;
  auto done = std::make_shared<std::promise<std::string>>();
  auto result = done->get_future();
  std::thread([done, work] { done->set_value(work()); }).detach();
  if (result.wait_for(std::chrono::seconds(60)) == std::future_status::ready) return result.get();
  g_stuck = true;
  return message;
}

void ShowBusy(App& app, const std::string& title) {
  std::vector<Hit> hits;
  Canvas canvas;
  Frame frame(app, canvas, hits);
  frame.y = 120;
  frame.Hero(Shape::kSunny, kMount, Icon::kHardDrive, title, "This takes a few seconds.");
  app.Present(std::move(canvas), 0);
}

void Key(Frame& frame, const Rect& rect, const std::string& label, Color color,
         std::function<void()> action) {
  float radius = std::min(rect.w, rect.h) / 2;
  frame.canvas.Round(rect, radius, color);
  frame.canvas.TextCentered(rect.x + rect.w / 2, rect.y + rect.h / 2 - 13, label, 20, kText,
                            Font::kBold);
  frame.Add(rect, radius, std::move(action));
}

std::optional<std::string> AskPin(App& app) {
  std::string pin;
  bool accepted = false;
  app.Show([&](Frame& frame) {
    frame.Header(kMount, "Enter PIN", "Unlock internal storage", Icon::kHardDrive);
    frame.canvas.TextCentered(frame.left + frame.width / 2, frame.y + 8,
                              std::string(pin.size(), '*'), 28, kText, Font::kBold);
    frame.y += 56;
    float width = (frame.width - 16) / 3;
    const char* labels[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "del", "0", "OK" };
    for (int i = 0; i < 12; ++i) {
      std::string label = labels[i];
      Rect rect{ frame.left + (i % 3) * (width + 8), frame.y + (i / 3) * 70, width, 62 };
      Key(frame, rect, label, label.size() > 1 ? kHigh : kSurface, [&, label] {
        if (label == "del") {
          if (!pin.empty()) pin.pop_back();
        } else if (label != "OK") {
          pin += label;
        } else if (pin.size() >= kMinimumLength) {
          accepted = true;
          app.Back();
        }
      });
    }
    frame.y += 280;
    frame.Button("Skip", Icon::kCheck, kHigh, kText, [&] { app.Back(); });
  });
  if (!accepted) return std::nullopt;
  return pin;
}

std::optional<std::string> AskPattern(App& app, int size) {
  std::vector<int> dots;
  bool accepted = false;
  auto add = [&](int dot) {
    auto used = [&](int value) { return std::find(dots.begin(), dots.end(), value) != dots.end(); };
    if (used(dot)) return;
    if (!dots.empty()) {
      int row = dots.back() / size, column = dots.back() % size;
      int rows = dot / size - row, columns = dot % size - column;
      int steps = std::gcd(rows, columns);
      for (int i = 1; i < steps; ++i) {
        int between = (row + rows / steps * i) * size + column + columns / steps * i;
        if (!used(between)) dots.push_back(between);
      }
    }
    dots.push_back(dot);
  };
  app.Show([&](Frame& frame) {
    frame.Header(kMount, "Enter pattern", "Tap the dots in order", Icon::kHardDrive);
    float cell = frame.width / size;
    for (int i = 0; i < size * size; ++i) {
      float side = std::min(cell - 8, 72.0f);
      Rect rect{ frame.left + (i % size) * cell + (cell - side) / 2,
                 frame.y + (i / size) * cell + (cell - side) / 2, side, side };
      auto at = std::find(dots.begin(), dots.end(), i);
      bool on = at != dots.end();
      Key(frame, rect, on ? std::to_string(at - dots.begin() + 1) : "", on ? kMount.container : kHigh,
          [&, i] { add(i); });
    }
    frame.y += cell * size + 12;
    frame.Button("Unlock", Icon::kCheck, kMount.accent, kMount.on_accent, [&] {
      if (dots.size() < kMinimumLength) return;
      accepted = true;
      app.Back();
    });
    frame.Button("Clear", Icon::kDelete, kHigh, kText, [&] { dots.clear(); });
    frame.Button("Skip", Icon::kCheck, kHigh, kText, [&] { app.Back(); });
  });
  if (!accepted) return std::nullopt;
  std::string pattern;
  for (int dot : dots) pattern += static_cast<char>('1' + dot);
  return pattern;
}

std::optional<std::string> Ask(App& app, const ScreenLock& lock) {
  if (lock.type == kCredentialPin) return AskPin(app);
  if (lock.type == kCredentialPattern) return AskPattern(app, lock.pattern_size);
  auto password = app.Prompt("Enter password", "", true);
  if (password && password->size() < kMinimumLength) return Ask(app, lock);
  return password;
}

}  // namespace

void UnlockData(App& app) {
  ShowBusy(app, "Reading keys");
  ScreenLock lock;
  std::string error = Limited(MountData);
  if (error.empty()) error = ReadScreenLock(&lock);
  while (error.empty()) {
    std::string credential;
    if (lock.type != kCredentialNone) {
      auto input = Ask(app, lock);
      if (!input) break;
      credential = *input;
      ShowBusy(app, "Unlocking");
    }
    std::string failure = Limited([credential] { return UnlockUser(credential); });
    app.ResetInput();
    if (failure.empty()) {
      StopKeyServices();
      app.ResetInput();
      app.Message(Shape::kSunny, kBackup, Icon::kCheck, "Unlocked",
                  "Internal storage is open, read only. To edit files, turn on Allow changes in Mount.");
      return;
    }
    if (lock.type == kCredentialNone || g_stuck) {
      error = failure;
      if (g_stuck) break;
    } else {
      app.Message(Shape::kGem, kWipe, Icon::kWarning, "Not unlocked", failure);
      if (app.Leaving()) break;
    }
  }
  StopKeyServices();
  app.ResetInput();
  if (!error.empty()) {
    app.Message(Shape::kGem, kWipe, Icon::kWarning, "Cannot unlock", error);
  }
}

}  // namespace lightning

// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include <math.h>

#include <algorithm>
#include <chrono>
#include <future>
#include <iterator>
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

void ShowBusy(App& app, const std::string& title, const std::string& body) {
  std::vector<Hit> hits;
  auto scene = std::make_shared<Scene>();
  Frame frame(app, *scene, hits);
  frame.Hero(Shape::kCookie, kInstall, Icon::kKey, title, body);
  app.Present(scene);
}

void UnlockHeader(App& app, Frame& frame, const std::string& failure, const std::string& hint) {
  const Tone& tone = failure.empty() ? kInstall : kWipe;
  Canvas& bar = frame.scene.fixed;
  frame.top = 200;
  bar.Round({ 0, 0, Canvas::Width(), frame.top }, 0, 40, tone.container);
  frame.scene.status = tone.on_container;
  float x = frame.left + 34;
  bar.DrawShape(failure.empty() ? Shape::kSunny : Shape::kTriangle, x, 80, 60, tone.accent);
  bar.DrawIcon(failure.empty() ? Icon::kLock : Icon::kLockReset, x, 80, 30, tone.on_accent);
  Rect skip{ frame.left + frame.width - 88, 56, 84, 48 };
  bar.Round(skip, 24, tone.glass);
  bar.TextCentered(skip.x + 42, skip.y + 14, "Skip", 16, tone.on_container, Font::kBold);
  frame.Add(skip, 24, [&app] { app.Back(); }, true, true);
  bar.Text(frame.left + 4, 120, failure.empty() ? "Unlock" : "Try again", 34, tone.on_container,
           Font::kTitle);
  bar.Text(frame.left + 5, 163, Canvas::Fit(failure.empty() ? hint : failure, frame.width - 10, 14),
           14, tone.on_container);
  frame.y = frame.top + 12;
}

std::optional<std::string> AskPin(App& app, const std::string& failure) {
  std::string pin;
  bool accepted = false;
  app.Show([&](Frame& frame) {
    UnlockHeader(app, frame, failure, "Enter your PIN to open internal storage");
    constexpr Shape kDots[] = { Shape::kCookie,  Shape::kSunny,   Shape::kFlower,
                                Shape::kClover, Shape::kScallop, Shape::kTriangle };
    float key = std::min(70.0f, (Canvas::Height() - frame.y - 90) / 4 - 8);
    float top = Canvas::Height() - 4 * (key + 8) - 20;
    float middle = (frame.top + top) / 2;
    size_t shown = std::min<size_t>(pin.size(), 10);
    float x = frame.left + frame.width / 2 - (shown - 1.0f) * 16.5f;
    for (size_t i = 0; i < shown; ++i) {
      frame.canvas.DrawShape(kDots[i % std::size(kDots)], x, middle, 24, kInstall.accent);
      x += 33;
    }
    float pad = std::min(frame.width, 330.0f);
    float left = frame.left + (frame.width - pad) / 2;
    float width = (pad - 16) / 3;
    for (int i = 0; i < 12; ++i) {
      Rect rect{ left + (i % 3) * (width + 8), top + (i / 3) * (key + 8), width, key };
      float cx = rect.x + width / 2;
      float cy = rect.y + key / 2;
      bool enter = i == 11;
      frame.canvas.Round(rect, key / 2, enter ? kInstall.accent : kHigh);
      if (i == 9) {
        frame.canvas.DrawIcon(Icon::kBackspace, cx, cy, 26, kText);
        frame.Add(rect, key / 2, [&] {
          if (!pin.empty()) pin.pop_back();
        });
      } else if (enter) {
        frame.canvas.DrawIcon(Icon::kCheck, cx, cy, 30, kInstall.on_accent);
        frame.Add(rect, key / 2, [&] {
          if (pin.size() < kMinimumLength) return;
          accepted = true;
          app.Back();
        });
      } else {
        std::string digit = std::to_string(i == 10 ? 0 : i + 1);
        frame.canvas.TextCentered(cx, cy - 17, digit, 26, kText, Font::kBold);
        frame.Add(rect, key / 2, [&, digit] { pin += digit; });
      }
    }
  });
  if (!accepted) return std::nullopt;
  return pin;
}

std::optional<std::string> AskPattern(App& app, int size, const std::string& failure) {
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
    UnlockHeader(app, frame, failure, "Draw your pattern to open internal storage");
    float side = std::min(frame.width, Canvas::Height() - frame.y - 40);
    side = std::min(side, 340.0f);
    float left = frame.left + (frame.width - side) / 2;
    float top = frame.y + (Canvas::Height() - frame.y - side) / 2;
    float cell = side / size;
    auto center = [=](int dot) {
      return std::pair{ left + (dot % size + 0.5f) * cell, top + (dot / size + 0.5f) * cell };
    };
    for (size_t i = 1; i < dots.size(); ++i) {
      auto [ax, ay] = center(dots[i - 1]);
      auto [bx, by] = center(dots[i]);
      int steps = std::max(1.0f, hypotf(bx - ax, by - ay) / 3);
      for (int step = 0; step <= steps; ++step) {
        float x = ax + (bx - ax) * step / steps;
        float y = ay + (by - ay) * step / steps;
        frame.canvas.Round({ x - 5, y - 5, 10, 10 }, 5, kInstall.accent);
      }
    }
    for (int i = 0; i < size * size; ++i) {
      auto [x, y] = center(i);
      bool on = std::find(dots.begin(), dots.end(), i) != dots.end();
      float radius = on ? 22 : 12;
      frame.canvas.Round({ x - radius, y - radius, radius * 2, radius * 2 }, radius,
                         on ? kInstall.accent : kOutline);
      frame.Add({ x - cell / 2, y - cell / 2, cell, cell }, cell / 2, [&, i] { add(i); });
    }
    frame.draw = [&, center, cell](float x, float y, bool up) {
      for (int i = 0; i < size * size; ++i) {
        auto [cx, cy] = center(i);
        if (hypotf(x - cx, y - cy) < cell * 0.38f) add(i);
      }
      if (!up) return;
      if (dots.size() >= kMinimumLength) {
        accepted = true;
        app.Back();
      } else {
        dots.clear();
      }
    };
    if (dots.size() >= kMinimumLength) {
      frame.Add({ frame.left, Canvas::Height() - 2, 1, 1 }, 1, [&] {
        accepted = true;
        app.Back();
      });
    }
  });
  if (!accepted) return std::nullopt;
  std::string pattern;
  for (int dot : dots) pattern += static_cast<char>('1' + dot);
  return pattern;
}

std::optional<std::string> Ask(App& app, const ScreenLock& lock, const std::string& failure) {
  if (lock.type == kCredentialPin) return AskPin(app, failure);
  if (lock.type == kCredentialPattern) return AskPattern(app, lock.pattern_size, failure);
  auto password =
      app.Prompt(failure.empty() ? "Unlock" : "Try again", "", true, failure.empty() ? kInstall : kWipe,
                 failure.empty() ? "Enter your password to open internal storage" : failure);
  if (password && password->size() < kMinimumLength) return Ask(app, lock, "That is too short.");
  return password;
}

}  // namespace

void UnlockData(App& app) {
  ShowBusy(app, "Reading keys", "Starting the phone's security services. This stops after a minute.");
  ScreenLock lock;
  std::string error = Limited(MountData);
  if (error.empty()) error = ReadScreenLock(&lock);
  std::string failure;
  while (error.empty()) {
    std::string credential;
    if (lock.type != kCredentialNone) {
      auto input = Ask(app, lock, failure);
      if (!input) break;
      credential = *input;
      ShowBusy(app, "Unlocking", "This takes a few seconds.");
    }
    failure = Limited([credential] { return UnlockUser(credential); });
    app.ResetInput();
    if (failure.empty()) {
      StopKeyServices();
      app.ResetInput();
      app.SelectStorage("/data/media/0");
      app.Toast("Storage unlocked, read only");
      return;
    }
    if (lock.type == kCredentialNone || g_stuck) error = failure;
  }
  StopKeyServices();
  app.ResetInput();
  if (!error.empty()) {
    app.Message(Shape::kTriangle, kWipe, Icon::kLockReset, "Cannot unlock", error);
  }
}

}  // namespace lightning

// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "keyboard.h"

namespace lightning {

void Keyboard(Frame& frame, int& layer, std::string& text, const std::function<void()>& enter) {
  static const char* const kLayers[3][3] = {
    { "qwertyuiop", "asdfghjkl;", "zxcvbnm./-" },
    { "QWERTYUIOP", "ASDFGHJKL:", "ZXCVBNM,?_" },
    { "1234567890", "!@#$%^&*()", "=+|\\'\"<>~`" },
  };
  float key = (frame.width - 36) / 10;
  auto press = [&frame](const Rect& rect, const std::string& label, std::function<void()> action,
                        Color color) {
    frame.canvas.Round(rect, 10, color);
    frame.canvas.TextCentered(rect.x + rect.w / 2, rect.y + 11, label, 15, kText);
    frame.Add(rect, 10, std::move(action));
  };
  for (int row = 0; row < 3; ++row) {
    const std::string keys = kLayers[layer][row];
    for (size_t i = 0; i < keys.size(); ++i) {
      std::string c(1, keys[i]);
      press({ frame.left + i * (key + 4), frame.y, key, 42 }, c, [&text, c] { text += c; },
            kSurface);
    }
    frame.y += 46;
  }
  float x = frame.left;
  float unit = (frame.width - 16) / 8;
  press({ x, frame.y, unit * 2, 44 }, layer == 0 ? "ABC" : layer == 1 ? "123" : "abc",
        [&layer] { layer = (layer + 1) % 3; }, kHigh);
  x += unit * 2 + 4;
  press({ x, frame.y, unit * 3, 44 }, "space", [&text] { text += ' '; }, kSurface);
  x += unit * 3 + 4;
  press({ x, frame.y, unit, 44 }, "{}", [&text] { text += "{}"; }, kSurface);
  x += unit + 4;
  press({ x, frame.y, unit, 44 }, "del",
        [&text] {
          if (!text.empty()) text.pop_back();
        },
        kHigh);
  x += unit + 4;
  press({ x, frame.y, unit, 44 }, "ok", enter, kHigh);
  frame.y += 50;
}

std::optional<std::string> App::Prompt(const std::string& title, const std::string& initial,
                                       bool hidden) {
  std::string text = initial;
  bool accepted = false;
  int layer = 0;
  Show([&](Frame& frame) {
    frame.Header(kSettings, title, "Type and press ok", Icon::kEdit);
    frame.canvas.Round({ frame.left, frame.y, frame.width, 56 }, 28, kSurface);
    std::string shown = (hidden ? std::string(text.size(), '*') : text) + "_";
    while (shown.size() > 1 && Canvas::Measure(shown, 18) > frame.width - 40) shown.erase(0, 1);
    frame.canvas.Text(frame.left + 20, frame.y + 16, shown, 18, kText);
    frame.y += 66;
    frame.Bottom(188);
    Keyboard(frame, layer, text, [this, &accepted] {
      accepted = true;
      Back();
    });
  });
  if (!accepted) return std::nullopt;
  return text;
}

}  // namespace lightning

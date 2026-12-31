// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "keyboard.h"

namespace lightning {

void Keyboard(Frame& frame, const Tone& tone, int& layer, std::string& text,
              const std::string& done, const std::function<void()>& enter) {
  static const char* const kLayers[4][3] = {
    { "qwertyuiop", "asdfghjkl", "zxcvbnm" },
    { "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM" },
    { "1234567890", "-/:;()$&@\"", ".,?!_|~'" },
    { "[]{}#%^*+=", "\\<>`-/:;()", ".,?!_|~'" },
  };
  Canvas& canvas = frame.scene.fixed;
  frame.dock = kKeyboardHeight;
  float base = Canvas::Height() - kKeyboardHeight;
  canvas.Fill({ 0, base, Canvas::Width(), kKeyboardHeight + 1 }, kSurface);
  float left = frame.left - 9;
  float width = frame.width + 18;
  float key = (width - 36) / 10;
  float y = base + 8;
  auto press = [&](float x, float w, const std::string& label, Icon icon, bool on,
                   std::function<void()> action, bool accent = false) {
    Rect rect{ x, y, w, 46 };
    Color content = accent ? tone.on_accent : on ? tone.on_container : kText;
    canvas.Round(rect, 12, accent ? tone.accent : on ? tone.container : kHigh);
    if (label.empty()) {
      canvas.DrawIcon(icon, x + w / 2, y + 23, 20, content);
    } else {
      float size = label.size() == 1 ? 18 : 14;
      canvas.TextCentered(x + w / 2, y + 23 - size * 0.65f, label, size, content,
                          label.size() == 1 ? Font::kRegular : Font::kBold);
    }
    frame.Add(rect, 12, std::move(action), false, true);
  };
  float side = key * 1.5f;
  for (int row = 0; row < 3; ++row) {
    const std::string keys = kLayers[layer][row];
    float x = left + (width - (keys.size() * (key + 4) - 4)) / 2;
    float cell = key;
    if (row == 2) {
      press(left, side, layer < 2 ? "" : layer == 2 ? "#+=" : "123", Icon::kShift, layer == 1,
            [&layer] { layer ^= 1; });
      press(left + width - side, side, "", Icon::kBackspace, false, [&text] {
        if (!text.empty()) text.pop_back();
      });
      x = left + side + 6;
      cell = (width - 2 * side - 12 - 4 * (keys.size() - 1)) / keys.size();
    }
    for (char c : keys) {
      press(x, cell, std::string(1, c), Icon::kEdit, false, [&layer, &text, c] {
        text += c;
        if (layer == 1) layer = 0;
      });
      x += cell + 4;
    }
    y += 52;
  }
  float x = left;
  press(x, side + 14, layer < 2 ? "123" : "abc", Icon::kEdit, false,
        [&layer] { layer = layer < 2 ? 2 : 0; });
  x += side + 18;
  float go = side + 34;
  press(x, width - side - 22 - go, "space", Icon::kEdit, false, [&text] { text += ' '; });
  press(left + width - go, go, done, Icon::kEdit, false, enter, true);
}

std::optional<std::string> App::Prompt(const std::string& title, const std::string& initial,
                                       bool hidden, const Tone& tone, const std::string& hint) {
  std::string text = initial;
  bool accepted = false;
  int layer = 0;
  Show([&](Frame& frame) {
    frame.Header(tone, title, hint, hidden ? Icon::kLock : Icon::kEdit,
                 hidden ? Shape::kSunny : Shape::kCookie);
    Rect field{ frame.left, frame.y, frame.width, 56 };
    frame.canvas.Round(field, 20, kSurface);
    std::string shown = hidden ? std::string(text.size(), '*') : text;
    while (shown.size() > 1 && Canvas::Measure(shown, 18) > frame.width - 40) shown.erase(0, 1);
    float end = frame.canvas.Text(field.x + 18, field.y + 16, shown, 18, kText);
    frame.canvas.Round({ field.x + 20 + end, field.y + 16, 2, 24 }, 1, tone.accent);
    frame.y += 66;
    Keyboard(frame, tone, layer, text, "Done", [this, &accepted] {
      accepted = true;
      Back();
    });
  });
  if (!accepted) return std::nullopt;
  return text;
}

}  // namespace lightning

// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

#include "recovery_ui/lightning_assets.h"

class GRSurface;

namespace lightning {

struct Color {
  uint8_t r, g, b, a;
};

constexpr Color Rgb(uint32_t rgb, uint8_t a = 255) {
  return { static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8),
           static_cast<uint8_t>(rgb), a };
}

struct Rect {
  float x, y, w, h;
  bool Contains(float px, float py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
};

enum class Font { kRegular, kBold, kMono, kTitle };
enum class Shape { kCookie, kSunny, kFlower, kClover, kScallop, kTriangle };

class Canvas {
 public:
  static bool LoadAssets();
  static bool SaveScreen(const std::string& path);
  static float Unit();
  static float Width();
  static float Height();
  static void Clear(Color color);

  void Fill(const Rect& rect, Color color);
  void Round(const Rect& rect, float radius, Color color);
  void Round(const Rect& rect, float top, float bottom, Color color);
  void Outline(const Rect& rect, float radius, float thickness, Color color);
  void DrawShape(Shape shape, float cx, float cy, float size, Color color);
  void DrawIcon(Icon icon, float cx, float cy, float size, Color color);
  float Text(float x, float y, const std::string& text, float size, Color color,
             Font font = Font::kRegular);
  void TextCentered(float cx, float y, const std::string& text, float size, Color color,
                    Font font = Font::kRegular);

  static float Measure(const std::string& text, float size, Font font = Font::kRegular);
  static std::string Fit(const std::string& text, float width, float size,
                         Font font = Font::kRegular);
  static std::vector<std::string> Wrap(const std::string& text, float width, float size,
                                       Font font = Font::kRegular);

  void Replay(float scroll) const;

 private:
  struct Op {
    int x, y, w, h;
    Color color;
    std::shared_ptr<GRSurface> mask;
  };

  void AddFill(int x, int y, int w, int h, Color color);
  void AddMask(int x, int y, std::shared_ptr<GRSurface> mask, Color color);
  void Corners(int x, int y, int w, int h, int top, int bottom, Color color);

  std::vector<Op> ops_;
};

}  // namespace lightning

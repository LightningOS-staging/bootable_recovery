// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "recovery_ui/lightning_canvas.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <tuple>

#include <android-base/logging.h>

#include "minui/minui.h"

namespace lightning {

namespace {

constexpr const char* kShapeCookie =
    "M50 4L54 5L57 8L60 11L63 13L67 14L71 13L76 13L80 15L82 18L83 23L83 27L84 30L86 33L90 35"
    "L93 38L95 42L95 46L92 50L90 53L88 57L89 60L90 65L91 69L90 73L87 76L83 77L78 78L75 80L73 83"
    "L71 87L69 91L66 93L62 93L57 92L53 90L50 89L47 90L43 92L38 93L34 93L31 91L29 87L27 83L25 80"
    "L22 78L17 77L13 76L10 73L9 69L10 65L11 60L12 57L10 53L8 50L5 46L5 42L7 38L10 35L14 33L16 31"
    "L17 27L17 23L18 18L20 15L24 13L29 13L33 14L37 13L40 11L43 8L46 5Z";
constexpr const char* kShapeSunny =
    "M50 4L54 5L57 8L61 10L64 10L69 9L73 10L76 13L77 18L79 21L82 23L87 24L90 27L91 31L90 36"
    "L90 39L92 43L95 46L96 50L95 54L92 57L90 61L90 64L91 69L90 73L87 76L82 77L79 79L77 82L76 87"
    "L73 90L69 91L64 90L61 90L57 92L54 95L50 96L46 95L43 92L39 90L36 90L31 91L27 90L24 87L23 82"
    "L21 79L18 77L13 76L10 73L9 69L10 64L10 61L8 57L5 54L4 50L5 46L8 43L10 39L10 36L9 31L10 27"
    "L13 24L18 23L21 21L23 18L24 13L27 10L31 9L36 10L39 10L43 8L46 5Z";
constexpr const char* kShapeGem = "M50 4L92 30L92 70L50 96L8 70L8 30Z";

struct Atlas {
  std::unique_ptr<GRSurface> surface;
  const FontMetrics* metrics;
};

std::mutex g_cache_mutex;
Atlas g_fonts[3];
std::unique_ptr<GRSurface> g_icons;
std::map<std::tuple<int, int, int>, std::shared_ptr<GRSurface>> g_cache;

std::unique_ptr<GRSurface> LoadAlpha(const std::string& name) {
  GRSurface* surface = nullptr;
  if (res_create_alpha_surface(("/system/etc/" + name + ".png").c_str(), &surface) < 0) {
    LOG(ERROR) << "Missing Lightning Recovery asset " << name;
    return nullptr;
  }
  return std::unique_ptr<GRSurface>(surface);
}

std::shared_ptr<GRSurface> NewMask(int w, int h) {
  std::shared_ptr<GRSurface> mask = GRSurface::Create(w, h, w, 1);
  if (mask) memset(mask->data(), 0, mask->data_size());
  return mask;
}

std::shared_ptr<GRSurface> Scale(const GRSurface& src, int sx, int sy, int sw, int sh, int dw,
                                 int dh) {
  auto mask = NewMask(dw, dh);
  if (!mask) return nullptr;
  constexpr int kSamples = 4;
  for (int y = 0; y < dh; ++y) {
    for (int x = 0; x < dw; ++x) {
      int sum = 0;
      for (int j = 0; j < kSamples; ++j) {
        int py = sy + static_cast<int>((y + (j + 0.5f) / kSamples) * sh / dh);
        for (int i = 0; i < kSamples; ++i) {
          int px = sx + static_cast<int>((x + (i + 0.5f) / kSamples) * sw / dw);
          sum += src.data()[py * src.row_bytes + px];
        }
      }
      mask->data()[y * dw + x] = sum / (kSamples * kSamples);
    }
  }
  return mask;
}

std::shared_ptr<GRSurface> CornerMask(int r, int corner) {
  auto key = std::make_tuple(0, corner, r);
  std::lock_guard<std::mutex> lock(g_cache_mutex);
  auto found = g_cache.find(key);
  if (found != g_cache.end()) return found->second;
  auto mask = NewMask(r, r);
  if (!mask) return nullptr;
  for (int y = 0; y < r; ++y) {
    for (int x = 0; x < r; ++x) {
      float dx = (corner & 1) ? x + 0.5f : r - x - 0.5f;
      float dy = (corner & 2) ? y + 0.5f : r - y - 0.5f;
      float cover = std::clamp(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f);
      mask->data()[y * r + x] = static_cast<uint8_t>(cover * 255);
    }
  }
  g_cache[key] = mask;
  return mask;
}

std::shared_ptr<GRSurface> ShapeMask(Shape shape, int size) {
  auto key = std::make_tuple(1, static_cast<int>(shape), size);
  std::lock_guard<std::mutex> lock(g_cache_mutex);
  auto found = g_cache.find(key);
  if (found != g_cache.end()) return found->second;

  const char* path = shape == Shape::kCookie  ? kShapeCookie
                     : shape == Shape::kSunny ? kShapeSunny
                                              : kShapeGem;
  std::vector<std::pair<float, float>> points;
  for (const char* p = path; *p && *p != 'Z';) {
    if (*p == 'M' || *p == 'L' || *p == ' ') ++p;
    char* end;
    float x = strtof(p, &end);
    float y = strtof(end, &end);
    points.emplace_back(x * size / 100, y * size / 100);
    p = end;
  }

  auto mask = NewMask(size, size);
  if (!mask) return nullptr;
  constexpr int kRows = 4;
  std::vector<float> coverage(size);
  std::vector<float> hits;
  for (int y = 0; y < size; ++y) {
    std::fill(coverage.begin(), coverage.end(), 0.0f);
    for (int s = 0; s < kRows; ++s) {
      float sy = y + (s + 0.5f) / kRows;
      hits.clear();
      for (size_t i = 0; i < points.size(); ++i) {
        auto [ax, ay] = points[i];
        auto [bx, by] = points[(i + 1) % points.size()];
        if ((ay <= sy) != (by <= sy)) hits.push_back(ax + (sy - ay) / (by - ay) * (bx - ax));
      }
      std::sort(hits.begin(), hits.end());
      for (size_t i = 0; i + 1 < hits.size(); i += 2) {
        for (int x = std::max(0, static_cast<int>(hits[i])); x < size && x < hits[i + 1]; ++x) {
          coverage[x] += std::max(0.0f, std::min(x + 1.0f, hits[i + 1]) -
                                            std::max(static_cast<float>(x), hits[i]));
        }
      }
    }
    for (int x = 0; x < size; ++x) {
      mask->data()[y * size + x] = static_cast<uint8_t>(std::min(1.0f, coverage[x] / kRows) * 255);
    }
  }
  g_cache[key] = mask;
  return mask;
}

std::shared_ptr<GRSurface> IconMask(Icon icon, int size) {
  auto key = std::make_tuple(2, static_cast<int>(icon), size);
  std::lock_guard<std::mutex> lock(g_cache_mutex);
  auto found = g_cache.find(key);
  if (found != g_cache.end()) return found->second;
  int index = static_cast<int>(icon);
  auto mask = Scale(*g_icons, (index % kIconColumns) * kIconCell,
                    (index / kIconColumns) * kIconCell, kIconCell, kIconCell, size, size);
  g_cache[key] = mask;
  return mask;
}

std::shared_ptr<GRSurface> GlyphMask(Font font, int glyph, int size) {
  auto key = std::make_tuple(3 + static_cast<int>(font), glyph, size);
  std::lock_guard<std::mutex> lock(g_cache_mutex);
  auto found = g_cache.find(key);
  if (found != g_cache.end()) return found->second;
  const Atlas& atlas = g_fonts[static_cast<int>(font)];
  const FontMetrics& m = *atlas.metrics;
  int w = std::max(1, m.cell_width * size / kFontSize);
  int h = std::max(1, m.cell_height * size / kFontSize);
  auto mask = Scale(*atlas.surface, (glyph % kFontColumns) * m.cell_width,
                    (glyph / kFontColumns) * m.cell_height, m.cell_width, m.cell_height, w, h);
  g_cache[key] = mask;
  return mask;
}

int Glyph(char c) {
  return (c < ' ' || c > '~') ? '?' - ' ' : c - ' ';
}

int Px(float dp) {
  return static_cast<int>(lroundf(dp * Canvas::Unit()));
}

}  // namespace

bool Canvas::LoadAssets() {
  if (g_icons) return true;
  const std::pair<const char*, const FontMetrics*> fonts[] = {
    { "lightning_regular", &kRegularMetrics },
    { "lightning_bold", &kBoldMetrics },
    { "lightning_mono", &kMonoMetrics },
  };
  for (int i = 0; i < 3; ++i) {
    g_fonts[i] = { LoadAlpha(fonts[i].first), fonts[i].second };
    if (!g_fonts[i].surface ||
        g_fonts[i].surface->width <
            static_cast<size_t>(fonts[i].second->cell_width * kFontColumns)) {
      return false;
    }
  }
  g_icons = LoadAlpha("lightning_icons");
  return g_icons != nullptr && g_icons->width >= kIconCell * kIconColumns;
}

float Canvas::Unit() {
  return std::min(gr_fb_width() / 390.0f, gr_fb_height() / 760.0f);
}

float Canvas::Width() {
  return gr_fb_width() / Unit();
}

float Canvas::Height() {
  return gr_fb_height() / Unit();
}

void Canvas::Clear(Color color) {
  gr_color(color.r, color.g, color.b, 255);
  gr_clear();
}

void Canvas::AddFill(int x, int y, int w, int h, Color color) {
  if (w > 0 && h > 0) ops_.push_back({ x, y, w, h, color, nullptr });
}

void Canvas::AddMask(int x, int y, std::shared_ptr<GRSurface> mask, Color color) {
  if (!mask) return;
  int w = mask->width;
  int h = mask->height;
  ops_.push_back({ x, y, w, h, color, std::move(mask) });
}

void Canvas::Corners(int x, int y, int w, int h, int top, int bottom, Color color) {
  if (top > 0) {
    AddMask(x, y, CornerMask(top, 0), color);
    AddMask(x + w - top, y, CornerMask(top, 1), color);
    AddFill(x + top, y, w - 2 * top, top, color);
  }
  AddFill(x, y + top, w, h - top - bottom, color);
  if (bottom > 0) {
    AddMask(x, y + h - bottom, CornerMask(bottom, 2), color);
    AddMask(x + w - bottom, y + h - bottom, CornerMask(bottom, 3), color);
    AddFill(x + bottom, y + h - bottom, w - 2 * bottom, bottom, color);
  }
}

void Canvas::Fill(const Rect& rect, Color color) {
  AddFill(Px(rect.x), Px(rect.y), Px(rect.w), Px(rect.h), color);
}

void Canvas::Round(const Rect& rect, float radius, Color color) {
  Round(rect, radius, radius, color);
}

void Canvas::Round(const Rect& rect, float top, float bottom, Color color) {
  int w = Px(rect.w);
  int h = Px(rect.h);
  int limit = std::min(w, h) / 2;
  Corners(Px(rect.x), Px(rect.y), w, h, std::min(Px(top), limit), std::min(Px(bottom), limit),
          color);
}

void Canvas::Outline(const Rect& rect, float radius, float thickness, Color color) {
  int w = Px(rect.w);
  int h = Px(rect.h);
  int t = std::max(1, Px(thickness));
  int r = std::min(Px(radius), std::min(w, h) / 2);
  if (w <= 2 * t || h <= 2 * t) return;
  auto mask = NewMask(w, h);
  if (!mask) return;
  auto inside = [](float x, float y, int bw, int bh, int br) {
    float dx = std::max({ br - x, x - (bw - br), 0.0f });
    float dy = std::max({ br - y, y - (bh - br), 0.0f });
    float edge = std::min({ x, y, bw - x, bh - y });
    float corner = br - sqrtf(dx * dx + dy * dy);
    return std::clamp(((dx > 0 && dy > 0) ? corner : edge) + 0.5f, 0.0f, 1.0f);
  };
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      float outer = inside(x + 0.5f, y + 0.5f, w, h, r);
      float inner = inside(x + 0.5f - t, y + 0.5f - t, w - 2 * t, h - 2 * t, std::max(0, r - t));
      mask->data()[y * w + x] = static_cast<uint8_t>(std::max(0.0f, outer - inner) * 255);
    }
  }
  AddMask(Px(rect.x), Px(rect.y), std::move(mask), color);
}

void Canvas::DrawShape(Shape shape, float cx, float cy, float size, Color color) {
  int s = Px(size);
  if (s > 0) AddMask(Px(cx) - s / 2, Px(cy) - s / 2, ShapeMask(shape, s), color);
}

void Canvas::DrawIcon(Icon icon, float cx, float cy, float size, Color color) {
  int s = Px(size);
  if (s > 0) AddMask(Px(cx) - s / 2, Px(cy) - s / 2, IconMask(icon, s), color);
}

float Canvas::Text(float x, float y, const std::string& text, float size, Color color, Font font) {
  const FontMetrics& m = *g_fonts[static_cast<int>(font)].metrics;
  int px = std::max(1, Px(size));
  float scale = static_cast<float>(px) / kFontSize;
  float pen = x * Unit();
  int top = Px(y + size * 0.65f) - static_cast<int>(m.cell_height * scale / 2);
  for (char c : text) {
    int glyph = Glyph(c);
    if (glyph != 0) {
      AddMask(static_cast<int>(pen - kFontPadding * scale), top, GlyphMask(font, glyph, px), color);
    }
    pen += m.advance[glyph] * scale;
  }
  return pen / Unit() - x;
}

void Canvas::TextCentered(float cx, float y, const std::string& text, float size, Color color,
                          Font font) {
  Text(cx - Measure(text, size, font) / 2, y, text, size, color, font);
}

float Canvas::Measure(const std::string& text, float size, Font font) {
  const FontMetrics& m = *g_fonts[static_cast<int>(font)].metrics;
  int total = 0;
  for (char c : text) total += m.advance[Glyph(c)];
  return total * size / kFontSize;
}

std::string Canvas::Fit(const std::string& text, float width, float size, Font font) {
  if (Measure(text, size, font) <= width) return text;
  std::string cut = text;
  while (!cut.empty() && Measure(cut + "...", size, font) > width) cut.pop_back();
  return cut + "...";
}

std::vector<std::string> Canvas::Wrap(const std::string& text, float width, float size, Font font) {
  std::vector<std::string> lines;
  std::string line;
  size_t space = std::string::npos;
  for (char c : text) {
    if (c == '\n') {
      lines.push_back(line);
      line.clear();
      space = std::string::npos;
      continue;
    }
    line += c;
    if (c == ' ') space = line.size() - 1;
    if (line.size() > 1 && Measure(line, size, font) > width) {
      size_t cut = space != std::string::npos ? space : line.size() - 1;
      lines.push_back(line.substr(0, cut));
      line.erase(0, space != std::string::npos ? cut + 1 : cut);
      space = std::string::npos;
    }
  }
  if (!line.empty()) lines.push_back(line);
  return lines;
}

void Canvas::Replay(float scroll) const {
  int offset = Px(scroll);
  int width = gr_fb_width();
  int height = gr_fb_height();
  for (const auto& op : ops_) {
    int y = op.y - offset;
    int left = std::max(0, op.x);
    int top = std::max(0, y);
    int right = std::min(width, op.x + op.w);
    int bottom = std::min(height, y + op.h);
    if (left >= right || top >= bottom) continue;
    gr_color(op.color.r, op.color.g, op.color.b, op.color.a);
    if (!op.mask) {
      gr_fill(left, top, right, bottom);
    } else if (right - left == op.w && bottom - top == op.h) {
      gr_texticon(op.x, y, op.mask.get());
    } else {
      auto part = NewMask(right - left, bottom - top);
      if (!part) continue;
      for (int row = 0; row < bottom - top; ++row) {
        memcpy(part->data() + row * part->row_bytes,
               op.mask->data() + (top - y + row) * op.mask->row_bytes + (left - op.x),
               right - left);
      }
      gr_texticon(left, top, part.get());
    }
  }
}

}  // namespace lightning

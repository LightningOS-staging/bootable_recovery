// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>

#include <deque>

#include <android-base/file.h>
#include <android-base/strings.h>

#include "keyboard.h"

namespace lightning {

namespace {

constexpr const char* kScript = "/tmp/lightning_cmd";
constexpr const char* kCwd = "/tmp/lightning_cwd";

std::string Quote(const std::string& text) {
  return "'" + android::base::StringReplace(text, "'", "'\\''", true) + "'";
}

void Execute(const std::string& command, std::string& cwd, std::deque<std::string>& output) {
  std::string script = "cd " + Quote(cwd) + "\ntrap 'pwd > " + kCwd + "' EXIT\n" + command + "\n";
  if (!android::base::WriteStringToFile(script, kScript)) return;
  std::string run = std::string("timeout 60 sh ") + kScript + " 2>&1 </dev/null";
  FILE* pipe = popen(run.c_str(), "re");
  if (!pipe) return;
  char buffer[512];
  size_t total = 0;
  while (fgets(buffer, sizeof(buffer), pipe) && total < (1 << 20)) {
    total += strlen(buffer);
    output.push_back(android::base::Trim(buffer));
    if (output.size() > 400) output.pop_front();
  }
  pclose(pipe);
  std::string now;
  if (android::base::ReadFileToString(kCwd, &now)) cwd = android::base::Trim(now);
}

}  // namespace

void TerminalPage(App& app) {
  std::string cwd = "/";
  std::string command;
  std::deque<std::string> output;
  int layer = 0;
  float back = 0;
  app.Show([&](Frame& frame) {
    frame.Header(kTerminal, "Terminal", "Root shell, commands stop after 60 s", Icon::kTerminal);
    float height = std::max(180.0f, Canvas::Height() - frame.y - 212);
    frame.canvas.Round({ frame.left, frame.y, frame.width, height }, 24, kBlack);
    size_t columns = std::max(1.0f, (frame.width - 28) / Canvas::Measure("m", 12, Font::kMono));
    std::vector<std::string> lines;
    auto wrap = [&](std::string line) {
      do {
        lines.push_back(line.substr(0, columns));
        line.erase(0, std::min(columns, line.size()));
      } while (!line.empty());
    };
    for (const auto& line : output) wrap(line);
    wrap(cwd + " # " + command + "_");
    size_t rows = (height - 24) / 17;
    float y = frame.y + 12;
    size_t hidden = lines.size() > rows ? lines.size() - rows : 0;
    back = std::clamp(back, 0.0f, hidden * 17.0f);
    size_t first = hidden - static_cast<size_t>(back / 17);
    frame.pan_area = { frame.left, frame.y, frame.width, height };
    frame.pan = [&](float dy) { back += dy; };
    for (size_t i = first; i < std::min(lines.size(), first + rows); ++i) {
      frame.canvas.Text(frame.left + 14, y, lines[i], 12, Rgb(0xd7e2ff), Font::kMono);
      y += 17;
    }
    frame.y += height + 10;
    Keyboard(frame, layer, command, [&] {
      if (command.empty()) return;
      output.push_back(cwd + " # " + command);
      Execute(command, cwd, output);
      command.clear();
      back = 0;
    });
    frame.stick_to_end = true;
  });
}

}  // namespace lightning

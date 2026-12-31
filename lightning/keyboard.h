// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <functional>
#include <string>

#include "app.h"

namespace lightning {

constexpr float kKeyboardHeight = 230;

void Keyboard(Frame& frame, const Tone& tone, int& layer, std::string& text,
              const std::string& done, const std::function<void()>& enter);

}  // namespace lightning

// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <functional>
#include <string>

#include "app.h"

namespace lightning {

void Keyboard(Frame& frame, int& layer, std::string& text, const std::function<void()>& enter);

}  // namespace lightning

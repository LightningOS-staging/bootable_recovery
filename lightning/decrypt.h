// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>

namespace lightning {

constexpr int kCredentialNone = -1;
constexpr int kCredentialPattern = 1;
constexpr int kCredentialPin = 3;

struct ScreenLock {
  int type = kCredentialNone;
  int pattern_size = 3;
};

bool DecryptSupported();
std::string MountData();
std::string ReadScreenLock(ScreenLock* lock);
std::string UnlockUser(const std::string& credential);
void StopKeyServices();
void ReleaseKeyServices();
bool CanAllowChanges();
std::string AllowChanges(bool allow);

}  // namespace lightning

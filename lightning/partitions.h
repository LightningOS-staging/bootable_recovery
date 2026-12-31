// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <stdint.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "app.h"

namespace lightning {

using Progress = std::function<bool(uint64_t)>;

std::string SlotSuffix();
bool MapLogical(std::string* error);
bool ReleaseSystem(std::string* error);
std::optional<std::string> PartitionDevice(const std::string& name);
std::string DeviceLabel(const std::string& device);
uint64_t DeviceSize(const std::string& path);
bool CopyImage(const std::string& source, bool source_gzip, const std::string& target,
               bool target_gzip, uint64_t* bytes, std::string* sha256, const Progress& progress);
bool WritePartition(const std::string& image, bool gzip, const std::string& device,
                    const std::string& sha256, const Progress& progress, std::string* error);
void ShowWorking(App& app, const std::string& title, const std::string& detail, int percent,
                 const Tone& tone = kInstall, Shape shape = Shape::kSunny, bool cancel = false);
int Execute(const std::vector<std::string>& args, std::string* output);
void OwnTree(const std::string& path);
bool Unmount(const std::string& device);

}  // namespace lightning

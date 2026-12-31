// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <stdint.h>

namespace lightning {

enum class Icon {
  kSystemUpdateAlt,
  kDeleteSweep,
  kBackup,
  kRestore,
  kFolderOpen,
  kTerminal,
  kHardDrive,
  kRestartAlt,
  kBuild,
  kTune,
  kBolt,
  kArrowBack,
  kUsb,
  kBattery5Bar,
  kFolder,
  kFolderZip,
  kAlbum,
  kPlaylistAddCheck,
  kVerified,
  kAdd,
  kChevronRight,
  kCheck,
  kWarning,
  kDeleteForever,
  kDelete,
  kMemory,
  kCached,
  kAndroid,
  kInventory2,
  kRocketLaunch,
  kEdit,
  kHistory,
  kDescription,
  kImage,
  kContentCopy,
  kContentPaste,
  kDriveFileMove,
  kCreateNewFolder,
  kSdCard,
  kHealing,
  kDeveloperMode,
  kDownload,
  kPowerSettingsNew,
  kCable,
  kBugReport,
  kVibration,
  kBrightness6,
  kSchedule,
  kBedtime,
  kSave,
  kHome,
  kAdb,
  kClose,
  kBackspace,
  kKeyboardReturn,
  kList,
  kSwapHoriz,
  kLock,
  kLockOpen,
  kLockReset,
  kKey,
  kArrowUpward,
  kCellTower,
  kGppMaybe,
  kEditOff,
  kSmartphone,
  kTimer,
  kSelectAll,
  kFilterList,
  kMoreHoriz,
  kPublishedWithChanges,
  kEject,
  kLabel,
  kScreenshot,
  kFlashlightOn,
  kShift,
  kMop,
  kMusicNote,
  kClearAll,
  kUsbOff,
  kVisibility,
};

constexpr int kIconCell = 128;
constexpr int kIconColumns = 8;

struct FontMetrics {
  int cell_width;
  int cell_height;
  uint8_t advance[95];
};

constexpr int kFontSize = 96;
constexpr int kFontColumns = 16;
constexpr int kFontPadding = 12;

constexpr FontMetrics kRegularMetrics = { 122, 114, {
    22, 29, 35, 71, 48, 82, 59, 19, 32, 32, 50, 49, 27, 32, 27, 27,
    52, 52, 52, 52, 52, 52, 52, 52, 52, 52, 28, 28, 49, 49, 49, 45,
    98, 58, 57, 61, 62, 52, 50, 63, 66, 25, 50, 57, 50, 82, 66, 66,
    55, 66, 56, 56, 53, 62, 57, 84, 55, 56, 54, 32, 27, 32, 54, 46,
    48, 50, 53, 49, 53, 49, 27, 53, 52, 23, 23, 47, 22, 80, 52, 53,
    53, 53, 32, 46, 30, 52, 44, 71, 44, 44, 44, 33, 27, 33, 51,
} };

constexpr FontMetrics kBoldMetrics = { 127, 114, {
    23, 32, 42, 74, 55, 88, 65, 22, 35, 35, 52, 53, 30, 33, 31, 30,
    54, 54, 54, 54, 54, 54, 54, 54, 54, 54, 31, 31, 53, 53, 53, 53,
    103, 65, 62, 64, 66, 56, 53, 66, 69, 29, 55, 63, 52, 88, 67, 69,
    60, 69, 61, 59, 57, 65, 63, 92, 60, 60, 58, 35, 30, 35, 56, 43,
    48, 56, 58, 53, 58, 54, 31, 58, 57, 27, 27, 54, 26, 86, 57, 57,
    58, 58, 36, 51, 33, 57, 50, 79, 50, 51, 48, 36, 31, 36, 56,
} };

constexpr FontMetrics kMonoMetrics = { 83, 114, {
    58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58,
    58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58,
    58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58,
    58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58,
    58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58,
    58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58, 58,
} };

constexpr FontMetrics kTitleMetrics = { 128, 114, {
    24, 32, 40, 74, 55, 90, 65, 21, 35, 35, 52, 53, 29, 33, 30, 31,
    56, 56, 56, 56, 56, 56, 56, 56, 56, 56, 30, 30, 53, 53, 53, 52,
    104, 65, 63, 67, 67, 57, 55, 68, 71, 28, 56, 64, 53, 90, 70, 71,
    61, 71, 62, 61, 58, 67, 64, 93, 61, 62, 59, 34, 31, 34, 56, 44,
    48, 57, 59, 55, 59, 55, 31, 59, 58, 26, 26, 54, 26, 89, 58, 59,
    59, 59, 37, 52, 34, 58, 50, 80, 51, 51, 49, 35, 30, 35, 57,
} };

}

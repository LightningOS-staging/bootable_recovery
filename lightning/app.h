// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "install/install.h"
#include "recovery_ui/device.h"
#include "recovery_ui/lightning_canvas.h"
#include "recovery_ui/screen_ui.h"

namespace lightning {

struct Tone {
  Color container, accent, on_accent;
};

constexpr Tone kInstall = { Rgb(0x1c3a8f), Rgb(0xb2c5ff), Rgb(0x00174b) };
constexpr Tone kWipe = { Rgb(0x7a1c16), Rgb(0xffb4ab), Rgb(0x410002) };
constexpr Tone kBackup = { Rgb(0x145a20), Rgb(0x8fd98c), Rgb(0x002106) };
constexpr Tone kRestore = { Rgb(0x0f4a48), Rgb(0x7fd4d1), Rgb(0x00201f) };
constexpr Tone kFiles = { Rgb(0x5a4300), Rgb(0xf2c02e), Rgb(0x231a00) };
constexpr Tone kTerminal = { Rgb(0x36485a), Rgb(0xb6c8db), Rgb(0x121c26) };
constexpr Tone kMount = { Rgb(0x4b3291), Rgb(0xd3bbff), Rgb(0x22005d) };
constexpr Tone kReboot = { Rgb(0x6b2c06), Rgb(0xffb68e), Rgb(0x331100) };
constexpr Tone kAdvanced = { Rgb(0x6e1f44), Rgb(0xffb0ca), Rgb(0x3e001e) };
constexpr Tone kSettings = { Rgb(0x384b00), Rgb(0xbfd880), Rgb(0x1a2100) };

constexpr Color kBackground = Rgb(0x111318);
constexpr Color kSurface = Rgb(0x1d2026);
constexpr Color kHigh = Rgb(0x2e3138);
constexpr Color kText = Rgb(0xe2e2e9);
constexpr Color kDim = Rgb(0xa9abb6);
constexpr Color kBlack = Rgb(0x000000);
constexpr Color kWhite = Rgb(0xffffff);

struct Item {
  Icon icon;
  std::string title;
  std::string subtitle;
  std::function<void()> action;
  std::optional<bool> checked;
  std::string end;
  std::function<void()> end_action;
};

struct Hit {
  Rect rect;
  float radius;
  std::function<void()> action;
  bool swipe;
  bool navigation;
};

class App;

class Frame {
 public:
  Frame(App& app, Canvas& canvas, std::vector<Hit>& hits);

  void Add(const Rect& rect, float radius, std::function<void()> action, bool swipe = false,
           bool navigation = false);
  void Header(const Tone& tone, const std::string& title, const std::string& subtitle, Icon icon);
  void List(const Tone& tone, const std::vector<Item>& items);
  void Button(const std::string& label, Icon icon, Color container, Color content,
              std::function<void()> action, bool swipe = false);
  void Hero(Shape shape, const Tone& tone, Icon icon, const std::string& title,
            const std::string& body);
  void Label(const std::string& text);
  void Actions(const std::vector<std::pair<Icon, std::pair<std::string, std::function<void()>>>>&
                   actions);
  void Bottom(float height);

  App& app;
  Canvas& canvas;
  float left;
  float width;
  float y = 36;
  bool scroll_keys = false;
  bool stick_to_end = false;
  Rect pan_area{};
  std::function<void(float)> pan;

 private:
  std::vector<Hit>& hits_;
};

struct Settings {
  bool vibrate = true;
  bool check_signature = true;
  int brightness = 0;
  int timezone = 0;
  int timeout = 120;

  void Load();
  void Save() const;
};

struct Storage {
  std::string label;
  std::string path;
  bool persistent;
};

void ForgetStorage();
bool DataReadable();
std::string DataState();
std::string DataHint();
void ExplainData(App& app);
bool MountedAt(const std::string& point);
bool DataReadOnly();
std::vector<Storage> Storages();
std::string HumanSize(uint64_t bytes);
void OwnByMedia(const std::string& path);

class App {
 public:
  using Builder = std::function<void(Frame&)>;

  App(Device* device, ScreenRecoveryUI* ui, bool* save_log);
  ~App();

  std::optional<Device::BuiltinAction> Run();

  void Show(const Builder& build);
  void Back();
  void Leave(Device::BuiltinAction action);
  void Classic();
  bool Leaving() const {
    return leave_.has_value();
  }

  bool Confirm(const std::string& title, const std::string& body, const std::string& button,
               Icon icon);
  void Message(Shape shape, const Tone& tone, Icon icon, const std::string& title,
               const std::string& body);
  void View(const std::string& title, const std::string& content);
  std::optional<std::string> Prompt(const std::string& title, const std::string& initial,
                                    bool hidden = false);

  std::optional<Storage> CurrentStorage();
  void SelectStorage(const std::string& path) {
    storage_path_ = path;
  }
  void PickStorage();

  void Apply();
  void Present(Canvas canvas, float scroll);
  void Present(std::shared_ptr<const Canvas> scene, float scroll);
  void ResetInput();

  Device* device;
  ScreenRecoveryUI* ui;
  bool* save_log;
  bool trusted;
  Settings settings;

 private:
  struct Touch {
    RecoveryUI::TouchPhase phase;
    float x, y;
  };

  void Home(Frame& frame);
  size_t Menu(const std::vector<std::string>& headers, const std::vector<std::string>& items);
  bool NextTouch(Touch* touch);
  void Buzz();

  std::optional<Device::BuiltinAction> leave_;
  bool classic_ = false;
  bool sideload_started_ = false;
  std::vector<bool*> pages_;
  std::string storage_path_;

  std::mutex touch_mutex_;
  std::deque<Touch> touches_;
};

std::optional<Device::BuiltinAction> Run(Device* device, bool* save_log);

InstallResult Sideload(Device* device, Device::BuiltinAction* reboot_action, bool* save_log);

void InstallPage(App& app);
void SideloadPage(App& app);
void WipePage(App& app);
void RebootPage(App& app);
void AdvancedPage(App& app);
void SettingsPage(App& app);
void BackupPage(App& app);
void RestorePage(App& app);
void FilesPage(App& app);
void TerminalPage(App& app);
void MountPage(App& app);
void UnlockData(App& app);

}  // namespace lightning

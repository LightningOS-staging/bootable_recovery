// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <deque>
#include <functional>
#include <memory>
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
  Color container, on_container, accent, on_accent, glass, track;
};

inline Tone kInstall, kWipe, kBackup, kRestore, kFiles, kTerminal, kMount, kReboot, kAdvanced,
    kSettings;
inline Color kBackground, kSurface, kHigh, kText, kDim, kOutline;

constexpr Color kBlack = Rgb(0x0b0c10);
constexpr Color kConsole = Rgb(0xdfe3ec);
constexpr float kDockHeight = 88;
constexpr int kHoldMs = 3000;

struct Item {
  Icon icon;
  std::string title;
  std::string subtitle;
  std::function<void()> action;
  std::optional<bool> checked;
  std::function<void()> check_action;
  bool toggle = false;
  const Tone* tone = nullptr;
  std::vector<std::pair<Icon, std::function<void()>>> buttons;
};

struct DockButton {
  std::string label;
  std::function<void()> action;
  bool primary = false;
  bool enabled = true;
  int hold_ms = 0;
};

struct Action {
  Icon icon;
  std::string label;
  std::function<void()> action;
};

struct Hit {
  Rect rect;
  float radius;
  std::function<void()> action;
  bool navigation;
  bool fixed;
  int hold_ms;
};

struct Scene {
  Canvas body;
  Canvas fixed;
  Color status;
};

class App;

class Frame {
 public:
  Frame(App& app, Scene& scene, std::vector<Hit>& hits);

  void Add(const Rect& rect, float radius, std::function<void()> action, bool navigation = false,
           bool fixed = false, int hold_ms = 0);
  void Header(const Tone& tone, const std::string& title, const std::string& subtitle, Icon icon,
              Shape shape = Shape::kCookie);
  void List(const Tone& tone, const std::vector<Item>& items);
  void Label(const std::string& text);
  void Note(const std::string& text);
  void Empty(const std::string& text);
  void Segments(const Tone& tone, const std::vector<std::string>& labels, int active,
                std::function<void(int)> action);
  void Path(const Tone& tone, const std::string& root, const std::string& dir,
            std::function<void(const std::string&)> open);
  void Hero(Shape shape, const Tone& tone, Icon icon, const std::string& title,
            const std::string& body, float below = 0);
  void Dock(const Tone& tone, const std::vector<DockButton>& buttons);
  void Actions(const std::vector<Action>& actions);

  App& app;
  Scene& scene;
  Canvas& canvas;
  float left;
  float width;
  float y = 50;
  float top = 0;
  float dock = 0;
  bool scroll_keys = false;
  bool stick_to_end = false;
  Rect pan_area{};
  std::function<void(float)> pan;
  std::function<void(float, float, bool)> draw;

 private:
  std::vector<Hit>& hits_;
};

struct Work {
  const Tone* tone;
  Shape shape;
  std::string title;
  std::string detail;
  int percent;
  std::string left;
  std::string right;
  std::vector<std::string> log;
  bool cancel = false;
};

void ApplyTheme(bool light);
void PaintWork(const Work& work);

struct Settings {
  bool vibrate = true;
  bool check_signature = true;
  int brightness = 0;
  int timezone = 0;
  int timeout = 120;
  bool light = false;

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
bool DataLocked();
std::string DataState();
std::string DataHint();
void ExplainData(App& app);
bool MountedAt(const std::string& point);
bool DataReadOnly();
std::vector<Storage> Storages();
bool SetDrive(const std::string& id, bool mounted);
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
               Icon icon, const Tone& tone = kWipe, Shape shape = Shape::kTriangle);
  void Message(Shape shape, const Tone& tone, Icon icon, const std::string& title,
               const std::string& body);
  void View(const std::string& title, const std::string& content,
            std::function<void()> save = nullptr);
  void Toast(const std::string& text) {
    toast_ = text;
  }
  std::optional<std::string> Prompt(const std::string& title, const std::string& initial,
                                    bool hidden = false, const Tone& tone = kSettings,
                                    const std::string& hint = "");

  std::optional<Storage> CurrentStorage();
  void SelectStorage(const std::string& path) {
    storage_path_ = path;
  }
  void PickStorage();

  void Apply();
  void Present(std::shared_ptr<const Scene> scene, float scroll = 0, Canvas overlay = {});
  void ResetInput();
  bool Cancelled();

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
  bool Hold(std::shared_ptr<const Scene> scene, float scroll, const Hit& hit, bool keys);
  void Screenshot();
  void Buzz();

  std::optional<Device::BuiltinAction> leave_;
  bool classic_ = false;
  bool sideload_started_ = false;
  std::vector<bool*> pages_;
  std::string storage_path_;
  std::string toast_;
  bool jump_to_end_ = false;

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

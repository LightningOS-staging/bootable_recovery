// SPDX-FileCopyrightText: 2026 LightningOS
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>

#include <algorithm>
#include <filesystem>
#include <set>

#include <android-base/strings.h>
#include <android-base/unique_fd.h>

#include "partitions.h"

namespace fs = std::filesystem;

namespace lightning {

namespace {

struct Entry {
  std::string path;
  std::string name;
  bool directory;
  uint64_t size;
};

std::vector<Entry> List(const std::string& dir) {
  std::vector<Entry> entries;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end && entries.size() < 500;
       it.increment(ec)) {
    std::error_code item;
    bool directory = it->is_directory(item) && !it->is_symlink(item);
    uint64_t size = directory || !it->is_regular_file(item) ? 0 : it->file_size(item);
    entries.push_back({ it->path(), it->path().filename(), directory, item ? 0 : size });
  }
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
    if (a.directory != b.directory) return a.directory;
    return a.name < b.name;
  });
  return entries;
}

std::string Paste(const std::string& source, const std::string& dir, bool move) {
  std::string target = dir + "/" + std::string(fs::path(source).filename());
  std::error_code ec;
  if (fs::exists(fs::symlink_status(target, ec))) return "A file with that name already exists.";
  if (android::base::StartsWith(dir + "/", source + "/")) return "A folder cannot go inside itself.";
  if (move && rename(source.c_str(), target.c_str()) == 0) return "";
  ec.clear();
  fs::copy(source, target, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
  if (ec) {
    std::error_code ignored;
    fs::remove_all(target, ignored);
    return ec.message();
  }
  OwnTree(target);
  if (move) fs::remove_all(source, ec);
  sync();
  return ec ? ec.message() : "";
}

bool ValidName(const std::optional<std::string>& name) {
  return name && !name->empty() && *name != "." && *name != ".." &&
         name->find('/') == std::string::npos;
}

std::string Describe(const std::set<std::string>& paths) {
  return paths.size() == 1 ? fs::path(*paths.begin()).filename().string()
                           : std::to_string(paths.size()) + " items";
}

void Fail(App& app, const std::string& error) {
  if (!error.empty()) {
    app.Message(Shape::kTriangle, kWipe, Icon::kWarning, "Could not do that", error);
  }
}

void Rename(App& app, const std::string& path) {
  auto name = app.Prompt("Rename", fs::path(path).filename(), false, kFiles);
  if (!ValidName(name)) return;
  std::string target = fs::path(path).parent_path() / *name;
  if (target == path) return;
  std::error_code ec;
  if (fs::exists(fs::symlink_status(target, ec))) {
    return Fail(app, "A file with that name already exists.");
  }
  if (rename(path.c_str(), target.c_str()) != 0) Fail(app, strerror(errno));
}

void Permissions(App& app, const std::set<std::string>& paths) {
  char current[8] = "644";
  struct stat info;
  if (stat(paths.begin()->c_str(), &info) == 0) {
    snprintf(current, sizeof(current), "%o", info.st_mode & 07777);
  }
  auto text = app.Prompt("Access", current, false, kFiles, "Numbers such as 644 or 755");
  if (!text) return;
  if (text->size() < 3 || text->size() > 4 ||
      text->find_first_not_of("01234567") != std::string::npos) {
    return Fail(app, "Use three or four digits from 0 to 7.");
  }
  mode_t mode = strtoul(text->c_str(), nullptr, 8);
  for (const auto& path : paths) {
    if (lstat(path.c_str(), &info) != 0 || S_ISLNK(info.st_mode)) continue;
    if (chmod(path.c_str(), mode) != 0) return Fail(app, strerror(errno));
  }
}

void ViewText(App& app, const std::string& path) {
  android::base::unique_fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
  std::string content(256 * 1024, '\0');
  ssize_t size = fd == -1 ? -1 : TEMP_FAILURE_RETRY(read(fd, content.data(), content.size()));
  if (size < 0) return Fail(app, strerror(errno));
  content.resize(size);
  for (char& c : content) {
    if (c != '\n' && (c < ' ' || c > '~')) c = c == '\t' ? ' ' : '.';
  }
  app.View(fs::path(path).filename(), content);
}

void Checksum(App& app, const std::string& path) {
  std::error_code ec;
  uint64_t size = fs::file_size(path, ec);
  std::string name = fs::path(path).filename();
  std::string sha;
  int last = -1;
  bool ok = CopyImage(path, false, "", false, nullptr, &sha, [&](uint64_t done) {
    int percent = size ? done * 100 / size : 0;
    if (percent != last) ShowWorking(app, "Reading", name, last = percent, kFiles, Shape::kCookie);
    return true;
  });
  app.ResetInput();
  if (!ok) return Fail(app, "The file could not be read.");
  app.View("SHA-256", name + "\n\n" + sha);
}

void Extract(App& app, const std::string& path) {
  std::string target = fs::path(path).replace_extension();
  std::error_code ec;
  if (fs::exists(fs::symlink_status(target, ec))) {
    return Fail(app, "A folder with that name already exists.");
  }
  ShowWorking(app, "Extracting", fs::path(path).filename(), -1, kFiles, Shape::kCookie);
  std::string log;
  int result = Execute({ "unzip", "-q", "-o", "-d", target, path }, &log);
  OwnTree(target);
  sync();
  app.ResetInput();
  if (result != 0) Fail(app, log.empty() ? "The zip is damaged." : log);
}

void Rename(App& app, std::set<std::string>& selected) {
  if (selected.size() != 1) return app.Toast("Select one item to rename");
  Rename(app, *selected.begin());
  selected.clear();
}

bool Writable(App& app, const std::string& dir) {
  if (access(dir.c_str(), W_OK) == 0) return true;
  bool internal = android::base::StartsWith(dir, "/data/") && DataReadOnly();
  bool open = false;
  app.Show([&](Frame& frame) {
    frame.Hero(Shape::kScallop, kMount, Icon::kEditOff, "Read only",
               internal ? "Internal storage cannot be edited until you turn on Allow changes."
                        : "This folder cannot be edited.");
    std::vector<DockButton> buttons{ { "Back", [&] { app.Back(); }, !internal } };
    if (internal) {
      buttons.push_back({ "Open Mount", [&] {
                           open = true;
                           app.Back();
                         }, true });
    }
    frame.Dock(kMount, buttons);
  });
  if (open) MountPage(app);
  return false;
}

void MorePage(App& app, const std::string& dir, std::set<std::string>& selected,
              std::string& filter) {
  app.Show([&](Frame& frame) {
    frame.Header(kFiles, "File actions", selected.empty() ? "Nothing selected" : Describe(selected),
                 Icon::kMoreHoriz, Shape::kCookie);
    auto add = [&](std::vector<Item>& items, Icon icon, const Tone& tone, const char* title,
                   const std::string& subtitle, std::function<void()> run) {
      items.push_back({ icon, title, subtitle,
                        [&app, run] {
                          run();
                          app.Back();
                        },
                        std::nullopt, nullptr, false, &tone });
    };
    std::vector<Item> items;
    if (selected.size() == 1) {
      const std::string path = *selected.begin();
      std::error_code ec;
      if (fs::is_regular_file(path, ec)) {
        add(items, Icon::kDescription, kTerminal, "View as text", "First 256 KB",
            [&, path] { ViewText(app, path); });
        add(items, Icon::kVerified, kBackup, "SHA-256", "Check a download",
            [&, path] { Checksum(app, path); });
        if (android::base::EndsWithIgnoreCase(path, ".zip")) {
          add(items, Icon::kFolderZip, kInstall, "Extract", "Into a new folder here", [&, path] {
            if (Writable(app, dir)) Extract(app, path);
          });
        }
      }
    }
    if (!selected.empty()) {
      add(items, Icon::kKey, kMount, "Access", "Numbers such as 644", [&] {
        if (Writable(app, dir)) Permissions(app, selected);
      });
      frame.List(kFiles, items);
    }
    frame.Label("This folder");
    std::vector<Item> folder;
    add(folder, Icon::kSelectAll, kFiles, "Select all", "", [&] {
      for (const auto& entry : List(dir)) {
        if (strcasestr(entry.name.c_str(), filter.c_str())) selected.insert(entry.path);
      }
    });
    if (!selected.empty()) {
      add(folder, Icon::kClose, kFiles, "Clear selection", "", [&] { selected.clear(); });
    }
    add(folder, Icon::kFilterList, kFiles, "Filter by name",
        filter.empty() ? "Every file is shown" : "Showing names with " + filter, [&] {
          if (auto text = app.Prompt("Filter", filter, false, kFiles, "Show names containing")) {
            filter = *text;
          }
          selected.clear();
        });
    frame.List(kFiles, folder);
  });
}

Icon FileIcon(const Entry& entry) {
  if (entry.directory) return Icon::kFolder;
  auto ends = [&](std::initializer_list<const char*> types) {
    return std::any_of(types.begin(), types.end(), [&](const char* type) {
      return android::base::EndsWithIgnoreCase(entry.name, type);
    });
  };
  if (ends({ ".zip", ".gz", ".tar", ".7z", ".rar" })) return Icon::kFolderZip;
  if (ends({ ".mp3", ".flac", ".ogg", ".m4a", ".wav" })) return Icon::kMusicNote;
  if (ends({ ".jpg", ".jpeg", ".png", ".webp", ".gif", ".heic" })) return Icon::kImage;
  if (ends({ ".img", ".iso" })) return Icon::kAlbum;
  return Icon::kDescription;
}

}  // namespace

void FilesPage(App& app) {
  std::string root;
  std::string dir;
  std::string filter;
  std::set<std::string> selected;
  std::set<std::string> clipboard;
  std::vector<Entry> entries;
  std::string listed;
  bool moving = false;
  app.Show([&](Frame& frame) {
    auto storage = app.CurrentStorage();
    auto open = [&](const std::string& path) {
      dir = path;
      selected.clear();
      filter.clear();
      listed.clear();
    };
    if (storage && storage->path != root) {
      root = storage->path;
      open(root);
    }
    if (listed != dir) {
      entries = List(dir);
      listed = dir;
    }
    std::string title = !selected.empty() ? std::to_string(selected.size()) + " selected"
                        : dir == root     ? "Files"
                                          : fs::path(dir).filename().string();
    frame.Header(kFiles, title, storage ? storage->label : "No storage", Icon::kFolderOpen,
                 Shape::kCookie);
    frame.Path(kFiles, root, dir, open);
    std::vector<Item> items;
    for (const auto& entry : entries) {
      if (strcasestr(entry.name.c_str(), filter.c_str()) == nullptr) continue;
      auto select = [&, path = entry.path] {
        if (!selected.erase(path)) selected.insert(path);
      };
      std::function<void()> action = select;
      if (entry.directory && selected.empty()) action = [open, path = entry.path] { open(path); };
      items.push_back({ FileIcon(entry), entry.name,
                        entry.directory ? "Folder" : HumanSize(entry.size), action,
                        selected.count(entry.path) > 0, select, false,
                        entry.directory ? &kFiles : &kTerminal });
    }
    if (items.empty()) {
      frame.Empty(filter.empty() ? "This folder is empty" : "No names contain " + filter);
    } else {
      frame.List(kFiles, items);
    }

    auto more = [&] {
      MorePage(app, dir, selected, filter);
      listed.clear();
    };
    if (!selected.empty()) {
      auto take = [&](bool move) {
        clipboard = selected;
        moving = move;
        selected.clear();
        app.Toast(move ? "Open a folder, then move" : "Open a folder, then paste");
      };
      frame.Actions({
          { Icon::kContentCopy, "Copy", [take] { take(false); } },
          { Icon::kDriveFileMove, "Move", [&, take] {
             if (Writable(app, dir)) take(true);
           } },
          { Icon::kEdit, "Rename", [&] {
             if (Writable(app, dir)) Rename(app, selected);
             listed.clear();
           } },
          { Icon::kDelete, "Delete", [&] {
             if (!Writable(app, dir) ||
                 !app.Confirm("Delete " + Describe(selected) + "?", "It cannot be undone.",
                              "Hold to delete", Icon::kDelete)) {
               return;
             }
             std::error_code ec;
             std::string error;
             for (const auto& path : selected) {
               fs::remove_all(path, ec);
               clipboard.erase(path);
               if (ec) error = ec.message();
             }
             selected.clear();
             listed.clear();
             sync();
             if (error.empty()) app.Toast("Deleted");
             Fail(app, error);
           } },
          { Icon::kMoreHoriz, "More", more },
      });
    } else if (!clipboard.empty()) {
      frame.Dock(kFiles, { { "Cancel", [&] { clipboard.clear(); } },
                           { (moving ? "Move " : "Paste ") + Describe(clipboard) + " here", [&] {
        if (!Writable(app, dir)) return;
        ShowWorking(app, moving ? "Moving" : "Copying", Describe(clipboard), -1, kFiles,
                    Shape::kCookie);
        std::string error;
        for (const auto& path : clipboard) {
          error = Paste(path, dir, moving);
          if (!error.empty()) {
            error = fs::path(path).filename().string() + ": " + error;
            break;
          }
        }
        clipboard.clear();
        listed.clear();
        app.ResetInput();
        if (error.empty()) app.Toast(moving ? "Moved" : "Copied");
        Fail(app, error);
      }, true } });
    } else {
      frame.Dock(kFiles, { { "Storage", [&] { app.PickStorage(); } },
                           { "More", more },
                           { "New folder", [&] {
        if (!Writable(app, dir)) return;
        auto name = app.Prompt("New folder", "", false, kFiles);
        if (!ValidName(name)) return;
        std::string path = dir + "/" + *name;
        if (mkdir(path.c_str(), 0775) != 0) return Fail(app, strerror(errno));
        OwnByMedia(path);
        listed.clear();
      }, true } });
    }
  });
}

}  // namespace lightning

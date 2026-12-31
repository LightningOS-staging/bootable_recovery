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
    app.Message(Shape::kGem, kWipe, Icon::kWarning, "Could not do that", error);
  }
}

void Rename(App& app, const std::string& path) {
  auto name = app.Prompt("Rename", fs::path(path).filename());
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
  auto text = app.Prompt("Permissions, such as 644", current);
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
    if (percent != last) ShowWorking(app, "Reading", name, last = percent);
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
  ShowWorking(app, "Extracting", fs::path(path).filename(), -1);
  std::string log;
  int result = Execute({ "unzip", "-q", "-o", "-d", target, path }, &log);
  OwnTree(target);
  sync();
  app.ResetInput();
  if (result != 0) Fail(app, log.empty() ? "The zip is damaged." : log);
}

void MorePage(App& app, const std::string& dir, std::set<std::string>& selected,
              std::string& filter) {
  bool writable = access(dir.c_str(), W_OK) == 0;
  app.Show([&](Frame& frame) {
    frame.Header(kFiles, "File actions", selected.empty() ? "Nothing selected" : Describe(selected),
                 Icon::kFolderOpen);
    std::vector<Item> items;
    auto add = [&](Icon icon, const char* title, const char* subtitle, std::function<void()> run) {
      items.push_back({ icon, title, subtitle, [&app, run] {
                         run();
                         app.Back();
                       } });
    };
    if (selected.size() == 1) {
      const std::string path = *selected.begin();
      std::error_code ec;
      if (fs::is_regular_file(path, ec)) {
        add(Icon::kDescription, "View as text", "First 256 KB", [&, path] { ViewText(app, path); });
        add(Icon::kVerified, "SHA-256", "Check the file", [&, path] { Checksum(app, path); });
        if (writable && android::base::EndsWithIgnoreCase(path, ".zip")) {
          add(Icon::kFolderZip, "Extract", "Into a new folder here",
              [&, path] { Extract(app, path); });
        }
      }
      if (writable) {
        add(Icon::kEdit, "Rename", "", [&, path] {
          Rename(app, path);
          selected.clear();
        });
      }
    }
    if (writable && !selected.empty()) {
      add(Icon::kTune, "Permissions", "", [&] { Permissions(app, selected); });
    }
    add(Icon::kPlaylistAddCheck, "Select all", "In this folder", [&] {
      for (const auto& entry : List(dir)) selected.insert(entry.path);
    });
    if (!selected.empty()) add(Icon::kClose, "Clear selection", "", [&] { selected.clear(); });
    add(Icon::kList, "Filter by name", filter.empty() ? "Show every file" : filter.c_str(), [&] {
      if (auto text = app.Prompt("Show names containing", filter)) filter = *text;
      selected.clear();
    });
    frame.List(kFiles, items);
  });
}

}  // namespace

void FilesPage(App& app) {
  std::string root;
  std::string dir;
  std::string filter;
  std::set<std::string> selected;
  std::set<std::string> clipboard;
  bool moving = false;
  app.Show([&](Frame& frame) {
    auto storage = app.CurrentStorage();
    if (storage && storage->path != root) {
      root = storage->path;
      dir = root;
      selected.clear();
      filter.clear();
    }
    frame.Header(kFiles, "Files", storage ? storage->label + dir.substr(root.size()) : "No storage",
                 Icon::kFolderOpen);
    std::vector<Item> items;
    items.push_back({ Icon::kSdCard, "Storage", storage ? storage->label : "",
                      [&] { app.PickStorage(); } });
    if (dir != root) {
      items.push_back({ Icon::kFolderOpen, "Up one folder", "", [&] {
                         dir = fs::path(dir).parent_path();
                         selected.clear();
                         filter.clear();
                       } });
    }
    for (const auto& entry : List(dir)) {
      if (strcasestr(entry.name.c_str(), filter.c_str()) == nullptr) continue;
      auto select = [&, path = entry.path] {
        if (!selected.erase(path)) selected.insert(path);
      };
      std::function<void()> open = select;
      if (entry.directory) {
        open = [&, path = entry.path] {
          dir = path;
          selected.clear();
          filter.clear();
        };
      }
      Item item{ entry.directory ? Icon::kFolder : Icon::kDescription, entry.name,
                 entry.directory ? "Folder" : HumanSize(entry.size), open };
      item.checked = selected.count(entry.path) > 0;
      item.end_action = select;
      items.push_back(std::move(item));
    }
    frame.List(kFiles, items);

    bool writable = access(dir.c_str(), W_OK) == 0;
    bool paste = writable && !clipboard.empty();
    frame.Bottom(paste ? 148 : 74);
    if (paste) {
      frame.Button("Paste " + Describe(clipboard), Icon::kContentPaste, kFiles.accent,
                   kFiles.on_accent, [&] {
                     ShowWorking(app, moving ? "Moving" : "Copying", Describe(clipboard), -1);
                     std::string error;
                     for (const auto& path : clipboard) {
                       error = Paste(path, dir, moving);
                       if (!error.empty()) {
                         error = fs::path(path).filename().string() + ": " + error;
                         break;
                       }
                     }
                     clipboard.clear();
                     app.ResetInput();
                     Fail(app, error);
                   });
    }
    auto take = [&](bool move) {
      if (selected.empty()) return;
      clipboard = selected;
      moving = move;
      selected.clear();
    };
    std::vector<std::pair<Icon, std::pair<std::string, std::function<void()>>>> actions;
    actions.push_back({ Icon::kContentCopy, { "Copy", [take] { take(false); } } });
    if (writable) {
      actions.push_back({ Icon::kDriveFileMove, { "Move", [take] { take(true); } } });
      actions.push_back({ Icon::kDelete, { "Delete", [&] {
        if (selected.empty()) return;
        if (!app.Confirm("Delete?", "This permanently deletes " + Describe(selected) + ".",
                         "Hold power for 3 seconds to delete", Icon::kDeleteForever)) {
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
        sync();
        Fail(app, error);
      } } });
      actions.push_back({ Icon::kCreateNewFolder, { "New", [&] {
        auto name = app.Prompt("New folder", "");
        if (!ValidName(name)) return;
        std::string path = dir + "/" + *name;
        if (mkdir(path.c_str(), 0775) != 0) return Fail(app, strerror(errno));
        OwnByMedia(path);
      } } });
    }
    actions.push_back({ Icon::kTune, { "More", [&] { MorePage(app, dir, selected, filter); } } });
    frame.Actions(actions);
  });
}

}  // namespace lightning

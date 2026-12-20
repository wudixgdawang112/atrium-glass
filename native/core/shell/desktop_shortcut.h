// Desktop shortcuts dragged or imported into Launchpad: which drops may be taken (a .lnk or .url
// directly on a desktop folder), reading a .lnk (target, arguments, start folder, icon, AUMID) or .url
// (URL, icon), moving it to the Recycle Bin, and undoing that move (moving the recorded item back,
// else a rebuilt file); plus the one-shot import of every shortcut on the desktop.
#pragma once

#include "shell/desktop_system_icons.h"

#include <windows.h>
#include <oleidl.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace atrium::desktop_shortcut {

struct ShortcutInfo {
    std::wstring path;             // the .lnk file on the desktop, full path
    std::wstring fileName;         // its file name (Foo.lnk)
    std::wstring name;             // display name shown in Launchpad and the notice
    std::wstring target;           // resolved, environment-expanded target path
    std::wstring arguments;        // the shortcut's arguments, kept as written
    std::wstring workingDirectory; // the shortcut's "Start in" folder, cleaned
    std::wstring iconPath;         // the icon location the shortcut names
    int iconIndex = 0;
    std::wstring description;
    std::wstring aumid; // System.AppUserModel.ID property, may be empty
    int showCmd = 0;    // SW_* the shortcut asks for, 0 when unset
};

struct DesktopDirs {
    std::wstring user;   // FOLDERID_Desktop, full path without a trailing separator
    std::wstring common; // FOLDERID_PublicDesktop, the same
};

enum class DropRejection { None, Missing, IsFolder, NotShortcut, NotDesktop, Unreadable, InvalidTarget, TooMany };

// The user's and the public desktop folders (SHGetKnownFolderPath), empty when unavailable.
DesktopDirs CurrentDesktopDirectories();
std::wstring ExpandEnvironment(std::wstring_view value);
bool HasLnkExtension(std::wstring_view path);
bool HasUrlExtension(std::wstring_view path);
bool IsDirectDesktopChild(std::wstring_view path, const DesktopDirs& dirs);
// Missing, IsFolder, NotShortcut, NotDesktop or None; never opens the file.
DropRejection CheckDroppedShortcutPath(std::wstring_view path, const DesktopDirs& dirs);

// Reads a .lnk or .url without the desktop-path rule (an existing catalog item may resolve through one).
// For a .lnk, InvalidTarget when the target is empty, missing or a folder; for a .url, InvalidTarget when
// the [InternetShortcut] URL is missing, empty or not a protocol URL.
bool ParseShortcutFile(const std::wstring& path, ShortcutInfo& out, DropRejection* why = nullptr);
// Everything a drop onto Launchpad must satisfy: directly on a desktop folder, a .lnk or .url, a file,
// a readable shortcut whose target is valid (a .lnk target exists and is not a folder; a .url has a URL).
bool ReadDesktopShortcut(std::wstring_view path, const DesktopDirs& dirs, ShortcutInfo& out, DropRejection* why = nullptr);

bool LooksLikeFilesystemPath(std::wstring_view path);
// True when `target` is a protocol URL (scheme ":" ...) rather than a filesystem path.
bool IsUrlTarget(std::wstring_view target);
// Case-insensitive, separator-unified, environment-expanded, long-name key of a target path; for a
// protocol URL, scheme and host are lowercased and the rest is kept as written.
std::wstring TargetKey(std::wstring_view target);

// Writes a .lnk at `path` with the info's target, arguments, start folder, icon, description, AUMID.
bool CreateShortcutFile(const ShortcutInfo& info, const std::wstring& path);
// Writes a .url (UTF-16LE with BOM) at `path` with the info's URL and icon location.
bool CreateUrlShortcutFile(const ShortcutInfo& info, const std::wstring& path);

struct UndoRecord {
    ShortcutInfo shortcut;
    std::vector<uint8_t> recyclePidl; // the Recycle Bin item IFileOperation reported, may be empty
};

// Re-validates the path, then moves the shortcut to the Recycle Bin with FOF_ALLOWUNDO.
bool MoveShortcutToRecycleBin(const ShortcutInfo& shortcut, const DesktopDirs& dirs, UndoRecord& undo, DropRejection* why = nullptr);

// Undo: the Recycle Bin's restore verb when the recorded item is still there, else a rebuilt .lnk or .url.
bool RestoreShortcut(const UndoRecord& undo, std::wstring* restoredPath = nullptr);
bool RestoreFromRecycleBin(const UndoRecord& undo);
bool RecreateShortcutFile(const ShortcutInfo& info, std::wstring* restoredPath = nullptr);

// Undo records kept for notice cards' actions while the process lives (UI thread only).
// Undoing tries the Recycle Bin's restore and a rebuilt file in-process; when a folder does not let
// this process create files (the public desktop allows deleting shortcuts but not writing there), the
// remaining records are handed to an elevated copy of this executable ("runas"), one prompt at most.
// An optional system-icon snapshot rides along with the shortcuts so one Revert restores both the
// files and the desktop icons the same action hid.
std::wstring RememberUndo(std::vector<UndoRecord> records, std::optional<desktop_system_icons::Snapshot> systemIcons = std::nullopt);
bool UndoByToken(std::wstring_view token);
// Writes or reads the records an elevated undo helper restores; RunUndoHelper returns 0 when every
// record in the manifest was restored, 2 when the manifest cannot be read.
bool SaveUndoManifest(const std::wstring& path, const std::vector<UndoRecord>& records);
int RunUndoHelper(const std::wstring& manifestPath);

// A drop of desktop shortcuts: every path must pass ReadDesktopShortcut, and the item is new when no
// Launchpad item has the same target key (case-insensitive) or an earlier item in the batch took it.
// Add when at least one item is new; Merge when all of them are already in Launchpad.
enum class ShortcutDropKind { None, Add, Merge };

constexpr size_t kMaxDropShortcuts = 32;

struct ShortcutDropItem {
    ShortcutInfo shortcut;
    std::wstring targetKey;
    bool isNew = false;
};

struct ShortcutDropPlan {
    ShortcutDropKind kind = ShortcutDropKind::None;
    DropRejection rejection = DropRejection::None;
    std::wstring rejectedPath;
    std::vector<ShortcutDropItem> items;
    size_t newCount = 0;
};

using TargetExistsFn = std::function<bool(const std::wstring& targetKey)>;
using CanAddShortcutsFn = std::function<bool(size_t newCount)>;
using AddShortcutsFn = std::function<bool(const std::vector<ShortcutInfo>& added)>;

ShortcutDropPlan PlanDesktopShortcutPaths(const std::vector<std::wstring>& paths, const DesktopDirs& dirs, const TargetExistsFn& targetExists);
ShortcutDropPlan PlanDesktopShortcutDrop(IDataObject* data, const DesktopDirs& dirs, const TargetExistsFn& targetExists);

struct ShortcutDropOutcome {
    ShortcutDropPlan plan;
    bool succeeded = false;
    DropRejection rejection = DropRejection::None;
    std::wstring rejectedPath;
    std::vector<UndoRecord> moved; // every shortcut moved to the Recycle Bin, duplicates included
    std::wstring undoToken;        // notice action token (empty when nothing moved)
};

// The processing behind IDropTarget::Drop, callable without mouse input: validate the CF_HDROP data,
// classify add/merge, move every shortcut to the Recycle Bin, let the caller add the new items, and
// remember the undo batch. A failure after some moves restores those already moved.
ShortcutDropOutcome RunDesktopShortcutPaths(const std::vector<std::wstring>& paths, const DesktopDirs& dirs, const TargetExistsFn& targetExists,
                                            const CanAddShortcutsFn& canAdd, const AddShortcutsFn& addNew);
ShortcutDropOutcome RunDesktopShortcutDrop(IDataObject* data, const DesktopDirs& dirs, const TargetExistsFn& targetExists, const CanAddShortcutsFn& canAdd,
                                           const AddShortcutsFn& addNew);

// One-shot import of the whole desktop: every .lnk and .url sitting directly in the user's or the
// public desktop folder (subfolders and other files are never touched), each judged on its own.
struct ShortcutImportOptions {
    bool hideSystemIcons = false;               // the "Move and hide system icons" action
    desktop_system_icons::Target systemIcons{}; // scratch-key target for tests; production uses the default
};

struct ShortcutImportOutcome {
    size_t scanned = 0;            // shortcut files found on both desktops
    size_t added = 0;              // moved to the Recycle Bin and new to Launchpad
    size_t existing = 0;           // moved to the Recycle Bin although Launchpad already had the target
    size_t skipped = 0;            // left on the desktop: invalid target, Launchpad full, or move failed
    std::vector<UndoRecord> moved; // every shortcut moved, new and existing alike
    std::wstring undoToken;        // notice action token (empty when nothing moved or hid)
    bool systemIconsRequested = false;
    size_t hiddenSystemIcons = 0;        // icons newly hidden by this import (already hidden ones untouched)
    size_t alreadyHiddenSystemIcons = 0; // icons already hidden before this import
    bool systemIconsChanged = false;     // registry values were written and are covered by undoToken
};

// The .lnk and .url files directly inside the user's and the public desktop folder, sorted by path.
std::vector<std::wstring> ListDesktopShortcutFiles(const DesktopDirs& dirs);

// Imports the whole desktop: a bad shortcut is skipped and counted instead of rejecting the batch, a
// shortcut whose target Launchpad already has still moves to the Recycle Bin, and the new shortcuts
// are handed to `addNew` as one list. The undo batch covers every moved shortcut and, when
// options.hideSystemIcons is set, the desktop system icons hidden after the import succeeds.
ShortcutImportOutcome RunDesktopShortcutImport(const DesktopDirs& dirs, const TargetExistsFn& targetExists, const CanAddShortcutsFn& canAdd,
                                               const AddShortcutsFn& addNew, const ShortcutImportOptions& options = ShortcutImportOptions{});

} // namespace atrium::desktop_shortcut

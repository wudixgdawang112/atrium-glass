// The desktop's five system icons (This PC, Control Panel, User Files, Network, Recycle Bin) hidden
// through Explorer's per-user HideDesktopIcons switch. Every value is recorded before the change so
// an undo can put each icon back exactly as it was, including a value that did not exist yet.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace atrium::desktop_system_icons {

// Key under HKEY_CURRENT_USER that holds the per-icon visibility values.
inline constexpr wchar_t kHideDesktopIconsKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons";
inline constexpr wchar_t kNewStartPanel[] = L"NewStartPanel";
inline constexpr wchar_t kClassicStartPanel[] = L"ClassicStartPanel";

struct SystemIcon {
    const wchar_t* name;  // display name, used in logs
    const wchar_t* clsid; // registry value name under each subkey
};

const std::vector<SystemIcon>& SystemIcons();

// One registry value: present with its exact bytes (so a non-DWORD or an unusual DWORD is restored
// untouched), or absent.
struct RegistryValue {
    bool present = false;
    DWORD type = 0;
    std::vector<uint8_t> data;
    DWORD dword = 0; // valid when type is REG_DWORD and data is four bytes
};

bool IsHiddenValue(const RegistryValue& value);

struct IconState {
    std::wstring clsid;
    RegistryValue newStartPanel;
    RegistryValue classicStartPanel;
};

// The values before a change. subKey is the HideDesktopIcons key relative to HKEY_CURRENT_USER.
struct Snapshot {
    std::wstring subKey;
    bool newStartPanelKeyExisted = false;
    bool classicStartPanelKeyExisted = false;
    std::vector<IconState> icons;
};

// Where to operate: an empty subKey means the real Explorer key; tests point it at a scratch key
// under HKEY_CURRENT_USER and can skip the shell notification.
struct Target {
    std::wstring subKey;
    bool refreshShell = true;
};

struct HideResult {
    bool succeeded = false;
    bool changed = false;     // at least one registry value was written
    size_t hidden = 0;        // icons that were visible (or absent) and are hidden now
    size_t alreadyHidden = 0; // icons left untouched because every existing value was already 1
    bool verified = false;    // reading the values back confirmed all five icons are hidden
    bool shellRefreshed = false;
    Snapshot snapshot;
};

// Reads all five icons from NewStartPanel and, when it exists, ClassicStartPanel.
bool ReadSnapshot(const std::wstring& subKey, Snapshot& snapshot);

// Sets the five icons hidden. NewStartPanel is created when missing; ClassicStartPanel is written
// only when it already exists. Icons already hidden are not rewritten. A partial failure rolls back
// to the snapshot, leaving hidden == 0.
HideResult HideSystemIcons(const Target& target = Target{});

// Puts the snapshot's values back verbatim, deleting values that were absent rather than writing 0.
bool RestoreSystemIcons(const Snapshot& snapshot, bool refreshShell = true);

} // namespace atrium::desktop_system_icons

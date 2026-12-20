// A notification as every source delivers it and the cards show it.
#pragma once

#include "icon_image.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace atrium {

struct Notice {
    uint64_t id = 0;
    std::wstring source;     // "test", "atrium", "windows"
    std::wstring app;        // sender's display name
    std::wstring appId;      // sender's AUMID, used to activate it
    std::wstring title, body;
    std::wstring action;     // "uri:<target>", "app:<aumid>" or empty
    uint32_t externalId = 0; // the listener's id (de-duplication)
    std::vector<uint32_t> externalIds; // all merged listener ids (kept until all are withdrawn)
    ULONGLONG time = 0;      // GetTickCount64 of the latest update
    int count = 1;           // merged notices
    bool unread = true;
    bool countUnread = true; // false for transient status/error toasts that should not bump the bell badge
    bool popupSuppressed = false;
    DWORD pid = 0;                 // sender process id when known (multi-instance isolation)
    std::wstring trayHostKey;      // hosted tray icon key when originated from a tray flash
    IconImage icon;                // resolved app logo for the notification card (empty = text-only)
    int64_t toastCreated = 0; // Windows creation time for an individually actionable toast, never its private launch arguments
    bool activationPending = false;
};

// Posts a Launchpad shortcut-import card through the resident host's message loop (notice_actions.cpp).
// The card's action undoes the recorded move; false when no host window is listening.
bool PostLaunchpadShortcutNotice(bool added, std::wstring_view undoToken);

// Posts the card for a whole-desktop shortcut import: the title names how many shortcuts moved to the
// Recycle Bin, the body breaks them into added / already in Launchpad / skipped, and the action undoes
// the move of every shortcut in the batch (new and existing alike). When the import also hid desktop
// system icons, hiddenSystemIcons and alreadyHiddenSystemIcons are named in the body.
bool PostLaunchpadImportNotice(size_t added, size_t existing, size_t skipped, std::wstring_view undoToken,
                               std::optional<size_t> hiddenSystemIcons = std::nullopt, size_t alreadyHiddenSystemIcons = 0);

} // namespace atrium

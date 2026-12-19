// Pass the physical Windows key down to the next hook so third-party shortcuts
// can see it. If it comes up alone, mask the system Start menu and release the
// key before opening Atrium Start. Ordinary combinations stay physical.
#pragma once

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <string_view>

namespace atrium {

// Win + letter shortcuts Atrium takes over instead of Windows. Every other Win
// combination stays physical and reaches Windows.
enum WinKeyShortcut : unsigned {
    WinKeyShortcutSearch = 1u << 0,
    WinKeyShortcutControlCenter = 1u << 1,
    WinKeyShortcutQuickLinks = 1u << 2,
    WinKeyShortcutTaskView = 1u << 3,
};

// WM_WIN_KEY wParam values above the bar digits (0: solo Win, 1..10: Win + digits).
inline constexpr WPARAM kWinKeyNotifySearch = 11;
inline constexpr WPARAM kWinKeyNotifyControlCenter = 12;
inline constexpr WPARAM kWinKeyNotifyQuickLinks = 13;
inline constexpr WPARAM kWinKeyNotifyTaskView = 14;

enum class WinKeyUse { Alone, Forwarded, BarDigit, Shortcut };

struct WinKeyAction {
    bool swallow = false, notify = false, maskRelease = false;
    WPARAM notifyParam = 0;
};

struct WinKeyState {
    DWORD key = 0, digit = 0;
    WinKeyUse use = WinKeyUse::Alone;
};

inline bool AsciiEqualIgnoreCase(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size())
        return false;
    auto lower = [](wchar_t c) { return (c >= L'A' && c <= L'Z') ? wchar_t(c + (L'a' - L'A')) : c; };
    for (size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i]))
            return false;
    }
    return true;
}

inline bool IsSystemStartMenuProcessName(std::wstring_view name)
{
    constexpr std::array<std::wstring_view, 4> kNames = {
        L"StartMenuExperienceHost.exe",
        L"SearchHost.exe",
        L"SearchApp.exe",
        L"SearchUI.exe",
    };
    return std::ranges::any_of(kNames, [name](std::wstring_view target) { return AsciiEqualIgnoreCase(name, target); });
}

bool IsSystemStartMenuWindow(HWND window);

inline bool IsWindowsKey(DWORD vk) { return vk == VK_LWIN || vk == VK_RWIN; }

// Ignore the current key-up when checking for stale state: the low-level hook
// runs before Windows applies that event to its asynchronous key state.
inline bool LostWindowsKey(const WinKeyState& s, DWORD vk, bool down, bool winAsyncDown) { return s.key != 0 && (vk != s.key || down) && !winAsyncDown; }

// The `WM_WIN_KEY` wParam for a Win + letter shortcut, or 0 when it is not one Atrium takes over.
inline WPARAM WinKeyShortcutNotify(DWORD vk, unsigned shortcuts)
{
    switch (vk) {
    case 'S': return (shortcuts & WinKeyShortcutSearch) != 0 ? kWinKeyNotifySearch : 0;
    case 'A': return (shortcuts & WinKeyShortcutControlCenter) != 0 ? kWinKeyNotifyControlCenter : 0;
    case 'X': return (shortcuts & WinKeyShortcutQuickLinks) != 0 ? kWinKeyNotifyQuickLinks : 0;
    case VK_TAB: return (shortcuts & WinKeyShortcutTaskView) != 0 ? kWinKeyNotifyTaskView : 0;
    default: return 0;
    }
}

inline WinKeyAction StepWinKey(WinKeyState& s, DWORD vk, bool down, bool winAsyncDown, bool passThrough, bool modified, bool injected, bool alone, bool numbers,
                               unsigned shortcuts = 0)
{
    const bool win = IsWindowsKey(vk);
    if (win && injected)
        return {};
    if (LostWindowsKey(s, vk, down, winAsyncDown))
        s = {};
    if (s.digit && vk != s.digit && (!s.key || (!win && down)))
        s.digit = 0;
    if (win && down) {
        if (!s.key) {
            s.key = vk;
            s.use = passThrough || modified ? WinKeyUse::Forwarded : WinKeyUse::Alone;
        } else if (vk != s.key) {
            s.use = WinKeyUse::Forwarded;
        }
        return {};
    }
    if (win) {
        if (vk != s.key)
            return {};
        s.key = 0;
        const bool notify = alone && s.use == WinKeyUse::Alone;
        return {.notify = notify, .maskRelease = notify || s.use == WinKeyUse::BarDigit || s.use == WinKeyUse::Shortcut};
    }
    if (s.digit && vk == s.digit && !injected) {
        if (!down)
            s.digit = 0;
        return {.swallow = true};
    }
    if (!down || !s.key || s.use == WinKeyUse::Forwarded)
        return {};
    if (numbers && vk >= '0' && vk <= '9' && !modified && !injected) {
        s.use = WinKeyUse::BarDigit;
        s.digit = vk;
        return {.swallow = true, .notify = true, .notifyParam = vk == '0' ? 10 : WPARAM(vk - '0')};
    }
    if (!modified && !injected) {
        if (const WPARAM notify = WinKeyShortcutNotify(vk, shortcuts); notify != 0) {
            s.use = WinKeyUse::Shortcut;
            s.digit = vk;
            return {.swallow = true, .notify = true, .notifyParam = notify};
        }
    }
    // KwikPaste can consume the physical V before Atrium sees it. Its Start
    // suppression key is also a non-Win key and cancels a pending solo tap here.
    s.use = WinKeyUse::Forwarded;
    return {};
}

class WinKey {
public:
    // Posts `msg` to `notify`: wParam 0 when the Windows key was pressed alone
    // (if `alone`), 1..10 for Win + 1..9, 0 (if `numbers`), or a kWinKeyNotify*
    // value for the Win + letter shortcuts.
    WinKey(HWND notify, UINT msg, bool alone, bool numbers);
    ~WinKey();
    WinKey(const WinKey&) = delete;
    WinKey& operator=(const WinKey&) = delete;
    // While Atrium's Start menu is open, the Windows key toggles it even if an elevated window still holds focus.
    void SetStartMenuOpen(bool open);

private:
    static bool OnKey(void* context, DWORD vk, DWORD scan, bool extended, bool down, bool injected, ULONG_PTR extraInfo);
    HWND notify_;
    UINT msg_;
    bool alone_, numbers_;
    std::atomic<bool> startMenuOpen_{false};
    WinKeyState state_;
    int keyToken_ = 0; // the shared hook's registration
};

// The Win + letter shortcuts in effect, set from the effective settings. They run
// through the active WinKey, or through a standalone hook while none exists (for
// example solo Win and Win + digits turned off).
void ConfigureWinKeyShortcuts(HWND notify, UINT msg, unsigned shortcuts);

} // namespace atrium

#include "shell/win_key.h"

#include "log.h"
#include "shell/games.h"
#include "shell/keyboard_hook.h"
#include "shell/process_integrity.h"

#include <dwmapi.h>
#include <winrt/base.h>

#include <iterator>
#include <utility>

namespace atrium {

namespace {

INPUT Key(DWORD vk, DWORD scan, bool extended)
{
    INPUT i{};
    i.type = INPUT_KEYBOARD;
    i.ki.wVk = WORD(vk);
    i.ki.wScan = WORD(scan);
    i.ki.dwFlags = extended ? KEYEVENTF_EXTENDEDKEY : 0;
    i.ki.dwExtraInfo = kAtriumSyntheticKey;
    return i;
}

// The shortcuts Atrium takes over (WinKeyShortcut bits), shared with the hook thread.
std::atomic<unsigned> g_shortcuts{0};
std::atomic<int> g_winKeyInstances{0};
std::atomic<HWND> g_shortcutNotify{nullptr};
std::atomic<UINT> g_shortcutMessage{0};

// Stands in for an active WinKey while solo Win and Win + digits are both off,
// so the four Win + letter shortcuts keep working on their own settings.
struct StandaloneWinKey {
    WinKeyState state;
    std::atomic<bool> startMenuOpen{false};
};

StandaloneWinKey g_standalone;
int g_standaloneToken = 0;

bool HandleKey(WinKeyState& state, const std::atomic<bool>& startMenuOpen, bool alone, bool numbers, HWND notify, UINT msg, DWORD vk, DWORD scan,
               bool extended, bool down, bool injected, ULONG_PTR extraInfo)
{
    if (extraInfo == kAtriumSyntheticKey || (injected && IsWindowsKey(vk)))
        return false;
    const bool winAsync = state.key != 0 && (vk != state.key || down) && (GetAsyncKeyState(int(state.key)) & 0x8000) != 0;
    const bool freshWin = IsWindowsKey(vk) && down && (!state.key || LostWindowsKey(state, vk, down, winAsync));
    const bool startOpen = startMenuOpen.load(std::memory_order_acquire);
    const HWND fg = (freshWin && !startOpen) ? GetForegroundWindow() : nullptr;
    const bool inGame = freshWin && !startOpen && GameInForeground();
    const bool passThrough = (fg != nullptr && (WindowHasHigherIntegrity(fg) || IsSystemStartMenuWindow(fg))) || inGame;
    const bool modified = (freshWin || (down && state.key != 0)) &&
                          ((GetAsyncKeyState(VK_SHIFT) | GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000) != 0;
    const WinKeyAction action = StepWinKey(state, vk, down, winAsync, passThrough, modified, injected, alone, numbers,
                                           g_shortcuts.load(std::memory_order_acquire));
    if (action.maskRelease) {
        // Keep the placeholder and release in a single batch. If Windows blocks
        // SendInput (for example after a focus change), pass the physical release.
        constexpr DWORD kMenuMaskKey = 0xE8;
        INPUT keys[] = {Key(kMenuMaskKey, 0, false), Key(kMenuMaskKey, 0, false), Key(vk, scan, extended)};
        keys[1].ki.dwFlags |= KEYEVENTF_KEYUP;
        keys[2].ki.dwFlags |= KEYEVENTF_KEYUP;
        if (SendInput(3, keys, sizeof(INPUT)) != 3)
            return false;
    }
    if (action.notify && notify)
        PostMessageW(notify, msg, action.notifyParam, 0);
    return action.swallow || action.maskRelease;
}

bool StandaloneOnKey(void* context, DWORD vk, DWORD scan, bool extended, bool down, bool injected, ULONG_PTR extraInfo)
{
    auto* self = static_cast<StandaloneWinKey*>(context);
    if (!self)
        return false;
    return HandleKey(self->state, self->startMenuOpen, false, false, g_shortcutNotify.load(std::memory_order_relaxed),
                     g_shortcutMessage.load(std::memory_order_relaxed), vk, scan, extended, down, injected, extraInfo);
}

void SyncStandaloneHook()
{
    const bool want = g_winKeyInstances.load(std::memory_order_acquire) == 0 && g_shortcuts.load(std::memory_order_acquire) != 0;
    if (want && g_standaloneToken == 0) {
        g_standalone.state = {};
        g_standaloneToken = KeyboardHook::Instance().Add(&StandaloneOnKey, &g_standalone);
    } else if (!want && g_standaloneToken != 0) {
        KeyboardHook::Instance().Remove(std::exchange(g_standaloneToken, 0));
        g_standalone.state = {};
    }
}

} // namespace

bool IsSystemStartMenuWindow(HWND window)
{
    if (!window || !IsWindowVisible(window))
        return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0)
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId())
        return false;
    winrt::handle proc{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    if (!proc)
        return false;
    wchar_t path[MAX_PATH * 4];
    DWORD len = DWORD(std::size(path));
    if (!QueryFullProcessImageNameW(proc.get(), 0, path, &len) || len == 0)
        return false;
    std::wstring_view full(path, len);
    const size_t slash = full.find_last_of(L"\\/");
    const std::wstring_view base = slash == std::wstring_view::npos ? full : full.substr(slash + 1);
    return IsSystemStartMenuProcessName(base);
}

WinKey::WinKey(HWND notify, UINT msg, bool alone, bool numbers) : notify_(notify), msg_(msg), alone_(alone), numbers_(numbers), keyToken_(0)
{
    g_winKeyInstances.fetch_add(1, std::memory_order_acq_rel);
    SyncStandaloneHook();
    keyToken_ = KeyboardHook::Instance().Add(&WinKey::OnKey, this);
    Log(L"winkey: watching the Windows key (%s%s%s)", alone_ ? L"start menu" : L"", alone_ && numbers_ ? L", " : L"", numbers_ ? L"Win + digits" : L"");
}

WinKey::~WinKey()
{
    KeyboardHook::Instance().Remove(keyToken_);
    g_winKeyInstances.fetch_sub(1, std::memory_order_acq_rel);
    SyncStandaloneHook();
}

void WinKey::SetStartMenuOpen(bool open) { startMenuOpen_.store(open, std::memory_order_release); }

bool WinKey::OnKey(void* context, DWORD vk, DWORD scan, bool extended, bool down, bool injected, ULONG_PTR extraInfo)
{
    auto* self = static_cast<WinKey*>(context);
    if (!self)
        return false;
    return HandleKey(self->state_, self->startMenuOpen_, self->alone_, self->numbers_, self->notify_, self->msg_, vk, scan, extended, down, injected,
                     extraInfo);
}

void ConfigureWinKeyShortcuts(HWND notify, UINT msg, unsigned shortcuts)
{
    g_shortcutNotify.store(notify, std::memory_order_relaxed);
    g_shortcutMessage.store(msg, std::memory_order_relaxed);
    g_shortcuts.store(shortcuts, std::memory_order_release);
    SyncStandaloneHook();
}

} // namespace atrium

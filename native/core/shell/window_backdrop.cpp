#include "shell/window_backdrop.h"

#include "log.h"
#include "win32_path.h"
#include "shell/process_integrity.h"
#include "shell/windows_build.h"

#include <dwmapi.h>
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace atrium {

namespace {

constexpr DWORD kMinBackdropBuild = 22621;
constexpr UINT kProcessQueueMessage = WM_APP + 1;
constexpr ULONGLONG kFlushBudgetMs = 6;
constexpr ULONGLONG kForegroundCooldownMs = 1000;
constexpr ULONGLONG kPidCacheTtlMs = 30000;
constexpr ULONGLONG kPidMissTtlMs = 5000;
constexpr size_t kMaxPending = 2048;
constexpr size_t kMaxRecords = 4096;
constexpr size_t kMaxPidCache = 512;
constexpr size_t kMaxExcluded = 64;

enum class BackdropMode { Off, Acrylic, Mica };

struct WindowRecord {
    DWORD pid = 0;
    int previous = -1; // attribute value before Atrium changed it, -1 unknown
    DWORD applied = 0;
    ULONGLONG lastApplyAt = 0;
    bool failed = false;
};

struct PidInfo {
    std::wstring program;
    bool higherIntegrity = false;
    ULONGLONG expiresAt = 0;
};

struct PendingWindow {
    HWND hwnd = nullptr;
    bool reapply = false;
    bool fresh = false;
};

struct State {
    HWND window = nullptr;
    HWINEVENTHOOK hooks[5] = {};
    bool hooksInstalled = false;
    bool running = false;
    bool flushPosted = false;
    bool rescanPending = false;
    bool lastPaused = false;
    BackdropMode mode = BackdropMode::Acrylic;
    std::function<bool()> pausedQuery;
    std::vector<std::wstring> excluded;
    std::vector<PendingWindow> queue;
    std::unordered_set<HWND> queued;
    std::unordered_map<HWND, WindowRecord> records;
    std::unordered_map<DWORD, PidInfo> pids;
};

State& S()
{
    static State state;
    return state;
}

bool IsPaused()
{
    const State& s = S();
    return s.pausedQuery && s.pausedQuery();
}

BackdropMode ParseMode(const std::wstring& value)
{
    if (_wcsicmp(value.c_str(), L"off") == 0)
        return BackdropMode::Off;
    if (_wcsicmp(value.c_str(), L"mica") == 0)
        return BackdropMode::Mica;
    return BackdropMode::Acrylic;
}

DWORD BackdropType(BackdropMode mode)
{
    switch (mode) {
    case BackdropMode::Off: return static_cast<DWORD>(DWMSBT_NONE);
    case BackdropMode::Mica: return static_cast<DWORD>(DWMSBT_MAINWINDOW);
    case BackdropMode::Acrylic: break;
    }
    return static_cast<DWORD>(DWMSBT_TRANSIENTWINDOW);
}

const wchar_t* ModeName(BackdropMode mode)
{
    switch (mode) {
    case BackdropMode::Off: return L"off";
    case BackdropMode::Mica: return L"mica";
    case BackdropMode::Acrylic: break;
    }
    return L"acrylic";
}

std::wstring_view TrimmedView(std::wstring_view text)
{
    const size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos)
        return {};
    const size_t last = text.find_last_not_of(L" \t\r\n");
    return text.substr(first, last - first + 1);
}

std::wstring_view BaseNameView(std::wstring_view path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring_view::npos ? path : path.substr(slash + 1);
}

std::vector<std::wstring> BuildExcluded(const std::vector<std::wstring>& entries)
{
    std::vector<std::wstring> out;
    for (const std::wstring& entry : entries) {
        const std::wstring_view base = BaseNameView(TrimmedView(entry));
        if (base.empty())
            continue;
        std::wstring name(base);
        bool duplicate = false;
        for (const std::wstring& existing : out)
            if (_wcsicmp(existing.c_str(), name.c_str()) == 0) {
                duplicate = true;
                break;
            }
        if (!duplicate)
            out.push_back(std::move(name));
        if (out.size() >= kMaxExcluded)
            break;
    }
    return out;
}

bool IsSystemWindowClass(const wchar_t* cls)
{
    static constexpr const wchar_t* kClasses[] = {
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"Progman",
        L"WorkerW",
        L"Windows.UI.Core.CoreWindow",
        L"MultitaskingViewFrame",
        L"ForegroundStaging",
        L"XamlExplorerHostIslandWindow",
        L"TopLevelWindowForOverflowXamlIsland",
        L"NotifyIconOverflowWindow",
        L"Shell_InputSwitchTopLevelWindow",
        L"TaskListThumbnailWnd",
        L"SysDragImage",
        L"tooltips_class32",
        L"#32768",
        L"SysShadow",
    };
    for (const wchar_t* name : kClasses)
        if (wcscmp(cls, name) == 0)
            return true;
    return false;
}

bool IsSystemProgram(const std::wstring& program)
{
    if (program.empty())
        return false;
    static constexpr const wchar_t* kPrograms[] = {
        L"dwm.exe",
        L"csrss.exe",
        L"winlogon.exe",
        L"logonui.exe",
        L"lockapp.exe",
        L"startmenuexperiencehost.exe",
        L"searchhost.exe",
        L"searchapp.exe",
        L"searchui.exe",
        L"shellexperiencehost.exe",
        L"shellhost.exe",
        L"textinputhost.exe",
        L"systemsettings.exe",
        L"sihost.exe",
        L"taskhostw.exe",
        L"runtimebroker.exe",
    };
    for (const wchar_t* name : kPrograms)
        if (_wcsicmp(program.c_str(), name) == 0)
            return true;
    return false;
}

bool IsExcludedProgram(const std::wstring& program)
{
    if (program.empty())
        return false;
    for (const std::wstring& entry : S().excluded) {
        if (_wcsicmp(entry.c_str(), program.c_str()) == 0)
            return true;
        // An entry given without its extension also matches the executable's stem.
        if (entry.find(L'.') == std::wstring::npos && program.size() > entry.size() && program[entry.size()] == L'.' &&
            _wcsnicmp(program.c_str(), entry.c_str(), entry.size()) == 0)
            return true;
    }
    return false;
}

struct ChildProcessSearch {
    HWND child = nullptr;
};

BOOL CALLBACK FindCoreWindowChild(HWND child, LPARAM param)
{
    wchar_t cls[64]{};
    if (GetClassNameW(child, cls, 64) > 0 && wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
        reinterpret_cast<ChildProcessSearch*>(param)->child = child;
        return FALSE;
    }
    return TRUE;
}

// A UWP app's frame window belongs to ApplicationFrameHost.exe; the app itself owns the CoreWindow
// inside it, and its exe name is the one exclusions and system-program checks care about.
DWORD ProgramPidForWindow(HWND hwnd, DWORD framePid)
{
    wchar_t cls[128]{};
    if (GetClassNameW(hwnd, cls, 128) <= 0 || wcscmp(cls, L"ApplicationFrameWindow") != 0)
        return framePid;
    ChildProcessSearch search;
    EnumChildWindows(hwnd, FindCoreWindowChild, reinterpret_cast<LPARAM>(&search));
    if (!search.child)
        return framePid;
    DWORD childPid = 0;
    GetWindowThreadProcessId(search.child, &childPid);
    return childPid ? childPid : framePid;
}

PidInfo LookupPid(DWORD pid, HWND hwnd)
{
    State& s = S();
    const ULONGLONG now = GetTickCount64();
    if (const auto it = s.pids.find(pid); it != s.pids.end() && now < it->second.expiresAt)
        return it->second;
    PidInfo info;
    info.program = std::wstring(BaseNameView(BestEffortProcessImagePath(pid)));
    info.higherIntegrity = WindowHasHigherIntegrity(hwnd);
    info.expiresAt = now + (info.program.empty() ? kPidMissTtlMs : kPidCacheTtlMs);
    if (s.pids.size() >= kMaxPidCache) {
        for (auto it = s.pids.begin(); it != s.pids.end();) {
            if (now >= it->second.expiresAt)
                it = s.pids.erase(it);
            else
                ++it;
        }
        if (s.pids.size() >= kMaxPidCache)
            s.pids.clear();
    }
    s.pids.insert_or_assign(pid, info);
    return info;
}

bool WindowIsShownAndUncloaked(HWND hwnd)
{
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
        return false;
    DWORD cloak = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloak, sizeof(cloak))) && cloak != 0)
        return false;
    return true;
}

bool WindowHasStandardFrame(HWND hwnd)
{
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    if ((style & WS_CHILD) != 0 || (style & WS_CAPTION) != WS_CAPTION)
        return false;
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
    if ((exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0)
        return false;
    wchar_t cls[128]{};
    if (GetClassNameW(hwnd, cls, 128) <= 0 || IsSystemWindowClass(cls))
        return false;
    return true;
}

void RestoreRecord(HWND hwnd, const WindowRecord& rec)
{
    if (rec.applied == 0 || !IsWindow(hwnd))
        return;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != rec.pid)
        return;
    const DWORD previous = rec.previous >= 0 ? static_cast<DWORD>(rec.previous) : static_cast<DWORD>(DWMSBT_NONE);
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &previous, sizeof(previous));
}

void RestoreAppliedWindows(bool eraseClean)
{
    State& s = S();
    for (auto it = s.records.begin(); it != s.records.end();) {
        RestoreRecord(it->first, it->second);
        if (!it->second.failed)
            it->second.applied = 0;
        if (eraseClean && !it->second.failed)
            it = s.records.erase(it);
        else
            ++it;
    }
}

void PruneRecords()
{
    State& s = S();
    for (auto it = s.records.begin(); it != s.records.end();) {
        if (!IsWindow(it->first))
            it = s.records.erase(it);
        else
            ++it;
    }
}

void ApplyToWindow(HWND hwnd, bool reapply, bool fresh)
{
    State& s = S();
    if (!s.running || !hwnd || !IsWindow(hwnd)) {
        s.records.erase(hwnd);
        return;
    }
    if (IsPaused())
        return;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd)
        return;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId())
        return;
    if (fresh)
        s.records.erase(hwnd);
    auto it = s.records.find(hwnd);
    if (it != s.records.end() && it->second.pid != pid) {
        s.records.erase(it);
        it = s.records.end();
    }
    if (it != s.records.end() && it->second.failed)
        return; // a window whose attribute was refused is not tried again
    if (s.mode == BackdropMode::Off) {
        if (it != s.records.end()) {
            RestoreRecord(hwnd, it->second);
            if (!it->second.failed)
                s.records.erase(it);
        }
        return;
    }
    if (!WindowIsShownAndUncloaked(hwnd) || !WindowHasStandardFrame(hwnd))
        return;

    const DWORD programPid = ProgramPidForWindow(hwnd, pid);
    const PidInfo info = LookupPid(programPid, hwnd);
    if (info.higherIntegrity || IsSystemProgram(info.program) || IsExcludedProgram(info.program)) {
        if (it != s.records.end()) {
            RestoreRecord(hwnd, it->second);
            if (!it->second.failed)
                s.records.erase(it);
        }
        return;
    }

    const DWORD target = BackdropType(s.mode);
    const ULONGLONG now = GetTickCount64();
    if (it != s.records.end() && it->second.applied == target) {
        if (!reapply || now - it->second.lastApplyAt < kForegroundCooldownMs)
            return;
    }

    int previous = -1;
    if (it != s.records.end() && it->second.applied != 0) {
        previous = it->second.previous;
    } else {
        DWORD current = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &current, sizeof(current))))
            previous = static_cast<int>(current);
    }
    const HRESULT hr = DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &target, sizeof(target));
    WindowRecord& rec = s.records[hwnd];
    rec.pid = pid;
    if (FAILED(hr)) {
        rec.failed = true;
        rec.applied = 0;
        return;
    }
    rec.previous = previous;
    rec.applied = target;
    rec.failed = false;
    rec.lastApplyAt = now;
    if (s.records.size() > kMaxRecords)
        PruneRecords();
}

void EnqueueWindow(HWND hwnd, bool reapply, bool fresh)
{
    State& s = S();
    if (!s.running || !hwnd)
        return;
    if (!s.queued.insert(hwnd).second) {
        if (reapply || fresh) {
            for (PendingWindow& pending : s.queue) {
                if (pending.hwnd == hwnd) {
                    pending.reapply = pending.reapply || reapply;
                    pending.fresh = pending.fresh || fresh;
                    break;
                }
            }
        }
        return;
    }
    if (s.queue.size() >= kMaxPending) {
        s.queued.erase(hwnd);
        s.rescanPending = true;
        return;
    }
    s.queue.push_back({hwnd, reapply, fresh});
    if (!s.flushPosted && s.window)
        s.flushPosted = PostMessageW(s.window, kProcessQueueMessage, 0, 0) != FALSE;
}

struct RescanContext {
    bool reapply = false;
};

BOOL CALLBACK RescanWindow(HWND hwnd, LPARAM param)
{
    if (!IsWindowVisible(hwnd))
        return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId())
        return TRUE;
    EnqueueWindow(hwnd, reinterpret_cast<const RescanContext*>(param)->reapply, false);
    return TRUE;
}

void EnqueueAllTopLevel(bool reapply)
{
    if (!S().running)
        return;
    RescanContext context{reapply};
    EnumWindows(RescanWindow, reinterpret_cast<LPARAM>(&context));
}

void ProcessQueue()
{
    State& s = S();
    if (!s.running)
        return;
    if (IsPaused()) {
        s.queue.clear();
        s.queued.clear();
        return;
    }
    const ULONGLONG start = GetTickCount64();
    while (!s.queue.empty()) {
        if (IsPaused()) {
            s.queue.clear();
            s.queued.clear();
            return;
        }
        if (GetTickCount64() - start >= kFlushBudgetMs)
            break;
        const PendingWindow pending = s.queue.back();
        s.queue.pop_back();
        s.queued.erase(pending.hwnd);
        ApplyToWindow(pending.hwnd, pending.reapply, pending.fresh);
    }
    if (s.queue.empty() && s.rescanPending) {
        s.rescanPending = false;
        EnqueueAllTopLevel(false);
    }
    if (!s.queue.empty() && !s.flushPosted && s.window)
        s.flushPosted = PostMessageW(s.window, kProcessQueueMessage, 0, 0) != FALSE;
}

LRESULT CALLBACK BackdropWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == kProcessQueueMessage) {
        S().flushPosted = false;
        ProcessQueue();
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void CALLBACK BackdropWinEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD)
{
    State& s = S();
    if (!s.running || !hwnd || s.mode == BackdropMode::Off)
        return;
    if (IsPaused())
        return;
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF)
        return;
    if (event == EVENT_OBJECT_CREATE) {
        if (GetAncestor(hwnd, GA_ROOT) == hwnd)
            EnqueueWindow(hwnd, false, true);
    } else if (event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_UNCLOAKED || event == EVENT_SYSTEM_MINIMIZEEND) {
        if (GetAncestor(hwnd, GA_ROOT) == hwnd)
            EnqueueWindow(hwnd, false, false);
    } else if (event == EVENT_SYSTEM_FOREGROUND) {
        if (HWND root = GetAncestor(hwnd, GA_ROOT))
            EnqueueWindow(root, true, false);
    }
}

void RemoveHooks()
{
    State& s = S();
    for (HWINEVENTHOOK& hook : s.hooks) {
        if (hook)
            UnhookWinEvent(hook);
        hook = nullptr;
    }
    s.hooksInstalled = false;
}

void InstallHooks()
{
    State& s = S();
    if (s.hooksInstalled)
        return;
    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    s.hooks[0] = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_CREATE, nullptr, BackdropWinEvent, 0, 0, flags);
    s.hooks[1] = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, BackdropWinEvent, 0, 0, flags);
    s.hooks[2] = SetWinEventHook(EVENT_OBJECT_UNCLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, BackdropWinEvent, 0, 0, flags);
    s.hooks[3] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, BackdropWinEvent, 0, 0, flags);
    s.hooks[4] = SetWinEventHook(EVENT_SYSTEM_MINIMIZEEND, EVENT_SYSTEM_MINIMIZEEND, nullptr, BackdropWinEvent, 0, 0, flags);
    s.hooksInstalled = true;
    if (!s.hooks[0] || !s.hooks[1] || !s.hooks[3])
        Log(L"backdrop: some window event hooks failed (%lu)", GetLastError());
}

} // namespace

void StartWindowBackdrop(const Settings& settings, std::function<bool()> pausedQuery)
{
    State& s = S();
    if (s.running) {
        ApplyWindowBackdropSettings(settings);
        return;
    }
    if (WindowsBuild() < kMinBackdropBuild) {
        Log(L"backdrop: build %lu has no system backdrop attribute; skipped", static_cast<unsigned long>(WindowsBuild()));
        return;
    }
    s.pausedQuery = std::move(pausedQuery);
    s.mode = ParseMode(settings.windowBackdrop);
    s.excluded = BuildExcluded(settings.windowBackdropExcluded);
    s.lastPaused = IsPaused();
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = BackdropWindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"AtriumWindowBackdrop";
    const ATOM windowClass = RegisterClassExW(&wc);
    const DWORD classError = windowClass ? ERROR_SUCCESS : GetLastError();
    s.window = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!s.window) {
        Log(L"backdrop: message window unavailable (%lu, class %lu)", GetLastError(), classError);
        s.pausedQuery = nullptr;
        return;
    }
    s.running = true;
    if (s.mode != BackdropMode::Off && !s.lastPaused) {
        InstallHooks();
        EnqueueAllTopLevel(false);
    }
    Log(L"backdrop: %s for other windows' title bars", ModeName(s.mode));
}

void ApplyWindowBackdropSettings(const Settings& settings)
{
    State& s = S();
    if (!s.running)
        return;
    const BackdropMode mode = ParseMode(settings.windowBackdrop);
    std::vector<std::wstring> excluded = BuildExcluded(settings.windowBackdropExcluded);
    if (mode == s.mode && excluded == s.excluded)
        return;
    s.mode = mode;
    s.excluded = std::move(excluded);
    if (mode == BackdropMode::Off) {
        RemoveHooks();
        s.queue.clear();
        s.queued.clear();
        s.rescanPending = false;
        if (!s.lastPaused) {
            RestoreAppliedWindows(true);
            Log(L"backdrop: off; other windows' title bars restored");
        }
        return;
    }
    if (s.lastPaused)
        return;
    InstallHooks();
    EnqueueAllTopLevel(true);
    Log(L"backdrop: %s", ModeName(mode));
}

void SyncWindowBackdropPause()
{
    State& s = S();
    if (!s.running)
        return;
    const bool paused = IsPaused();
    if (paused == s.lastPaused)
        return;
    s.lastPaused = paused;
    if (paused) {
        RemoveHooks();
        s.queue.clear();
        s.queued.clear();
        s.rescanPending = false;
        return;
    }
    if (s.mode == BackdropMode::Off) {
        RestoreAppliedWindows(true);
        Log(L"backdrop: off; other windows' title bars restored");
        return;
    }
    InstallHooks();
    EnqueueAllTopLevel(true);
}

void StopWindowBackdrop()
{
    State& s = S();
    if (!s.running)
        return;
    s.running = false;
    RemoveHooks();
    if (s.window) {
        HWND window = s.window;
        s.window = nullptr;
        DestroyWindow(window);
    }
    for (const auto& [hwnd, rec] : s.records)
        RestoreRecord(hwnd, rec);
    s.records.clear();
    s.queue.clear();
    s.queued.clear();
    s.pids.clear();
    s.pausedQuery = nullptr;
    s.flushPosted = false;
    s.rescanPending = false;
    s.lastPaused = false;
    s.mode = BackdropMode::Acrylic;
    s.excluded.clear();
}

} // namespace atrium

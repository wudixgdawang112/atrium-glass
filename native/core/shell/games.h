// Games, for everything that must keep out of their way. A program is a game when it is in Windows'
// Game Bar's list (the GameConfigStore, by program path), under the game stores' library folders, or
// marked by the user for Stage Manager (stageExcluded paths: the settings app's "find games"). A
// borderless full-screen window is also a game when its program is not listed anywhere: it must cover
// its whole monitor with no caption and no resize frame (WS_CAPTION and WS_THICKFRAME absent), its
// window class must be a game engine's (IsGameEngineClass), and its program must not be a known
// full-screen non-game (IsNonGameFullscreenProcess: browsers, video players, presentation, meeting
// and recording tools), so a video, a browser in full screen or a slide show never counts. Any app
// holding the screen exclusively (Direct3D full screen) counts as well. A game in front filling its
// screen (full screen or borderless) brings nothing up over it from the pointer, and Stage Manager
// never puts its windows away. Cheap enough per call: program paths are cached by process, and the
// borderless check rejects ordinary captioned windows before reading any geometry.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace atrium {

// Pure predicate: whether a window with `windowRect` and `style` is a borderless/fullscreen game window
// covering `monitorRect` (rejecting captioned maximized windows).
inline bool IsFullscreenGameBounds(const RECT& windowRect, const RECT& monitorRect, DWORD style, bool zoomed)
{
    if (zoomed && (style & WS_CAPTION) == WS_CAPTION)
        return false;
    return windowRect.left <= monitorRect.left && windowRect.top <= monitorRect.top && windowRect.right >= monitorRect.right &&
           windowRect.bottom >= monitorRect.bottom;
}

// Pure predicate: whether a window covers `monitorRect` as a borderless full-screen surface: neither a
// caption (WS_CAPTION) nor a resize frame (WS_THICKFRAME). A maximized captioned or resizable window
// is an ordinary desktop app, and a normal window is smaller than its monitor anyway.
inline bool IsBorderlessFullscreenBounds(const RECT& windowRect, const RECT& monitorRect, DWORD style)
{
    if ((style & (WS_CAPTION | WS_THICKFRAME)) != 0)
        return false;
    return windowRect.left <= monitorRect.left && windowRect.top <= monitorRect.top && windowRect.right >= monitorRect.right &&
           windowRect.bottom >= monitorRect.bottom;
}

// Pure predicate: window classes game engines give their game window. Editors and tools built with
// the same engines carry a caption or resize frame, which IsBorderlessFullscreenBounds turns away;
// browsers, video players and presentation windows do not use these classes at all.
inline bool IsGameEngineClass(std::wstring_view className)
{
    constexpr std::wstring_view kGameClasses[] = {
        L"UnityWndClass",   // Unity
        L"UnrealWindow",    // Unreal Engine 4 and 5
        L"RiotWindowClass", // Riot Games
        L"Valve001",        // Source engine
        L"SDL_app",         // SDL 2 and 3
        L"GLFW30",          // GLFW 3 (Minecraft Java 1.19 and later, many indie games)
        L"LWJGL",           // earlier Minecraft Java
    };
    auto lower = [](wchar_t c) { return (c >= L'A' && c <= L'Z') ? wchar_t(c + (L'a' - L'A')) : c; };
    for (std::wstring_view game : kGameClasses) {
        if (game.size() != className.size())
            continue;
        bool same = true;
        for (size_t i = 0; i < game.size() && same; ++i)
            same = lower(className[i]) == lower(game[i]);
        if (same)
            return true;
    }
    return false;
}

// Pure predicate: programs that show a borderless full-screen window but are not games: browsers,
// video players, slide shows and documents, meeting and recording tools. `foldedPath` is the
// program's image path in lower case; the list holds file stems without ".exe". Several of these
// never use a game engine's window class, but a player or recorder built on SDL must still not make
// Atrium think a game took the screen.
inline bool IsNonGameFullscreenProcess(std::wstring_view foldedPath)
{
    constexpr std::wstring_view kNonGameStems[] = {
        // Browsers.
        L"chrome",
        L"msedge",
        L"brave",
        L"vivaldi",
        L"opera",
        L"opera_gx",
        L"chromium",
        L"chrome_proxy",
        L"msedge_proxy",
        L"firefox",
        L"arc",
        L"zen",
        L"waterfox",
        L"librewolf",
        L"floorp",
        L"360chrome",
        L"360se",
        L"qqbrowser",
        L"centbrowser",
        L"sogouexplorer",
        L"2345explorer",
        L"maxthon",
        // Video players.
        L"vlc",
        L"potplayer",
        L"potplayermini",
        L"potplayermini64",
        L"mpv",
        L"mpc-hc",
        L"mpc-hc64",
        L"mpc-be",
        L"mpc-be64",
        L"kmplayer",
        L"smplayer",
        L"kodi",
        L"wmplayer",
        L"plex",
        L"plexmediaplayer",
        L"stremio",
        L"bilibili",
        L"qqlive",
        // Slide shows and documents.
        L"powerpnt",
        L"wpp",
        L"wps",
        L"wpsoffice",
        L"et",
        L"soffice",
        L"simpress",
        L"swriter",
        L"scalc",
        L"desktopeditors",
        L"onlyoffice-desktopeditors",
        L"acrobat",
        L"acrord32",
        L"foxitpdfreader",
        L"foxitpdfeditor",
        L"sumatrapdf",
        L"winword",
        L"excel",
        L"onenote",
        L"onenotem",
        // Meetings and recording.
        L"zoom",
        L"teams",
        L"ms-teams",
        L"wemeetapp",
        L"voovmeeting",
        L"webexmta",
        L"webex",
        L"skype",
        L"discord",
        L"obs64",
        L"obs32",
        L"obs",
        L"streamlabs",
        L"jianyingpro",
        L"capcut",
    };
    const size_t slash = foldedPath.find_last_of(L"\\/");
    std::wstring_view name = slash == std::wstring_view::npos ? foldedPath : foldedPath.substr(slash + 1);
    if (name.ends_with(L".exe"))
        name.remove_suffix(4);
    return std::find(std::begin(kNonGameStems), std::end(kNonGameStems), name) != std::end(kNonGameStems);
}

// Pure predicate: whether a borderless full-screen window is a game. `nonGameProcess` is
// IsNonGameFullscreenProcess of the window's program path. Games known by path (the Game Bar list,
// store folders, the user's paths) are already recognized without this; the rule extends recognition
// to games installed elsewhere that run borderless full screen from a game engine's window class.
inline bool IsBorderlessGameFullscreen(const RECT& windowRect, const RECT& monitorRect, DWORD style, std::wstring_view className, bool nonGameProcess)
{
    if (nonGameProcess || !IsGameEngineClass(className))
        return false;
    return IsBorderlessFullscreenBounds(windowRect, monitorRect, style);
}

// Pure predicate: whether a cached PID entry is still valid at `nowMs`.
inline bool IsGamePidCacheValid(ULONGLONG nowMs, ULONGLONG expiresAtMs, uint64_t entryGen, uint64_t currentGen)
{
    return entryGen == currentGen && nowMs < expiresAtMs;
}

// The stageExcluded entries that are paths (folders end in a backslash): games the user marked.
void SetUserGames(const std::vector<std::wstring>& entries);
// Whether `window` belongs to a game: its program is known by path, or it is a borderless full-screen
// window of a game engine's class from a program that is not a known full-screen non-game.
bool IsGameWindow(HWND window);
// `window`'s game as an entry of the stageExcluded list, as the settings app's "find games" writes it:
// its store library folder (...\steamapps\common\<game>\ with the slash), else its program's path. Empty when
// it is not a game, or the user's list has it already.
std::wstring GameListEntry(HWND window);
// Pure store-path helpers: true when `path` belongs to an excluded helper/launcher under a store
// folder, or belongs to a recognized game under a store library folder.
bool IsExcludedStoreAppPath(std::wstring_view path);
bool IsStoreGamePath(std::wstring_view path);
// The window in front on `monitor` is a game filling it (or the screen is held exclusively).
bool GameInFront(HMONITOR monitor);
// The window in front belongs to a game and must keep its keys: a game in any window state by program,
// a borderless full-screen game by engine class, or an app holding the screen exclusively. Atrium's
// own popups in front do not count. Safe on the low-level keyboard hook thread: no window is waited
// on, and the foreground program's path is cached per process.
bool GameInForeground();
// Returns the PID of the foreground exclusive/game window or any open game window among `windows`.
std::uint32_t FindRunningGamePid(const std::vector<HWND>& windows);
// True while `pid` is still running (`processHandle` avoids reopening when already watched).
bool IsProcessAlive(std::uint32_t pid, HANDLE processHandle = nullptr);

} // namespace atrium

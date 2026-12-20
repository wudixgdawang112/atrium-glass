#include "shell/game_pause.h"
#include "shell/games.h"

#include <gtest/gtest.h>

using namespace atrium;

namespace {

TEST(GamePauseTest, DisabledSettingResetsActivePause)
{
    GamePauseState s;
    const auto noop = StepGamePause(s, false, 4242, false);
    EXPECT_EQ(noop.action, GamePauseAction::None);
    EXPECT_FALSE(s.paused);
    EXPECT_FALSE(noop.watchProcess);

    const auto enter = StepGamePause(s, true, 4242, false);
    EXPECT_EQ(enter.action, GamePauseAction::EnterPause);
    EXPECT_TRUE(s.paused);
    EXPECT_EQ(s.gamePid, 4242u);

    const auto off = StepGamePause(s, false, 4242, true);
    EXPECT_EQ(off.action, GamePauseAction::ExitPause);
    EXPECT_FALSE(s.paused);
    EXPECT_FALSE(s.manualResumePending);
    EXPECT_EQ(s.gamePid, 0u);
    EXPECT_FALSE(off.watchProcess);
}

TEST(GamePauseTest, StaysPausedAcrossAltTabAndResumesWhenGameExits)
{
    GamePauseState s;
    const auto enter = StepGamePause(s, true, 1234, false);
    EXPECT_EQ(enter.action, GamePauseAction::EnterPause);
    EXPECT_TRUE(s.paused);
    EXPECT_EQ(s.gamePid, 1234u);
    EXPECT_TRUE(enter.watchProcess);
    EXPECT_EQ(enter.watchPid, 1234u);

    // Switching away via Win or Alt+Tab keeps the game alive while detectedGamePid drops to 0.
    const auto altTab = StepGamePause(s, true, 0, true);
    EXPECT_EQ(altTab.action, GamePauseAction::None);
    EXPECT_TRUE(s.paused);
    EXPECT_TRUE(altTab.watchProcess);
    EXPECT_EQ(altTab.watchPid, 1234u);

    // Once the watched game process exits, Atrium resumes automatically.
    const auto exit = StepGamePause(s, true, 0, false);
    EXPECT_EQ(exit.action, GamePauseAction::ExitPause);
    EXPECT_FALSE(s.paused);
    EXPECT_EQ(s.gamePid, 0u);
    EXPECT_FALSE(exit.watchProcess);
}

TEST(GamePauseTest, ManualResumeWaitsUntilGameExitsOrNewGameStarts)
{
    GamePauseState s;
    StepGamePause(s, true, 100, false);

    const auto manual = StepGamePause(s, true, 100, true, true);
    EXPECT_EQ(manual.action, GamePauseAction::ExitPause);
    EXPECT_FALSE(s.paused);
    EXPECT_TRUE(s.manualResumePending);
    EXPECT_TRUE(manual.watchProcess);
    EXPECT_EQ(manual.watchPid, 100u);

    // Focusing the same game again does not re-trigger pause after manual resume.
    const auto sameGame = StepGamePause(s, true, 100, true);
    EXPECT_EQ(sameGame.action, GamePauseAction::None);
    EXPECT_FALSE(s.paused);
    EXPECT_TRUE(s.manualResumePending);

    // Launching a different game overrides manualResumePending for the old game.
    const auto secondGame = StepGamePause(s, true, 200, true);
    EXPECT_EQ(secondGame.action, GamePauseAction::EnterPause);
    EXPECT_TRUE(s.paused);
    EXPECT_FALSE(s.manualResumePending);
    EXPECT_EQ(s.gamePid, 200u);

    // When a manually resumed game exits cleanly, future launches pause normally again.
    StepGamePause(s, true, 200, true, true);
    const auto exited = StepGamePause(s, true, 0, false);
    EXPECT_EQ(exited.action, GamePauseAction::None);
    EXPECT_FALSE(s.manualResumePending);
    EXPECT_EQ(s.gamePid, 0u);

    const auto relaunch = StepGamePause(s, true, 300, false);
    EXPECT_EQ(relaunch.action, GamePauseAction::EnterPause);
    EXPECT_TRUE(s.paused);
    EXPECT_EQ(s.gamePid, 300u);
}

TEST(GamePauseTest, HandsOffWatchToNextGameWithoutUnpausing)
{
    GamePauseState s;
    StepGamePause(s, true, 100, false);

    const auto handoff = StepGamePause(s, true, 200, false);
    EXPECT_EQ(handoff.action, GamePauseAction::None);
    EXPECT_TRUE(s.paused);
    EXPECT_EQ(s.gamePid, 200u);
    EXPECT_TRUE(handoff.watchProcess);
    EXPECT_EQ(handoff.watchPid, 200u);
}

TEST(GamePauseTest, EffectiveSettingsSuspendsOverlaysAndHooksWithoutMutatingUserSettings)
{
    Settings user;
    user.bar = true;
    user.menuBar = true;
    user.widgets = true;
    user.stageManager = true;
    user.hideTaskbar = true;
    user.hideBanners = true;
    user.winKeyStart = true;
    user.winNumbers = true;
    user.winKeySearch = true;
    user.winKeyControlCenter = true;
    user.winKeyQuickLinks = true;
    user.winKeyTaskView = true;
    user.windowPeek = true;
    user.genieMinimize = true;
    user.imeStatus = true;
    user.imeBubble = true;
    user.trayHost = true;
    user.showNowPlaying = true;
    user.pauseDuringGames = true;

    GamePauseState s;
    const Settings active = EffectiveSettingsForRuntime(user, s);
    EXPECT_TRUE(active.bar);
    EXPECT_TRUE(active.hideTaskbar);
    EXPECT_TRUE(active.winKeyStart);
    EXPECT_TRUE(active.winKeySearch);
    EXPECT_TRUE(active.winKeyControlCenter);
    EXPECT_TRUE(active.winKeyQuickLinks);
    EXPECT_TRUE(active.winKeyTaskView);
    EXPECT_TRUE(active.trayHost);
    EXPECT_TRUE(active.showNowPlaying);

    s.paused = true;
    const Settings paused = EffectiveSettingsForRuntime(user, s);
    EXPECT_FALSE(paused.bar);
    EXPECT_FALSE(paused.menuBar);
    EXPECT_FALSE(paused.widgets);
    EXPECT_FALSE(paused.stageManager);
    EXPECT_FALSE(paused.hideTaskbar);
    EXPECT_FALSE(paused.hideBanners);
    EXPECT_FALSE(paused.winKeyStart);
    EXPECT_FALSE(paused.winNumbers);
    EXPECT_FALSE(paused.winKeySearch);
    EXPECT_FALSE(paused.winKeyControlCenter);
    EXPECT_FALSE(paused.winKeyQuickLinks);
    EXPECT_FALSE(paused.winKeyTaskView);
    EXPECT_FALSE(paused.windowPeek);
    EXPECT_FALSE(paused.genieMinimize);
    EXPECT_FALSE(paused.imeStatus);
    EXPECT_FALSE(paused.imeBubble);
    EXPECT_FALSE(paused.trayHost);
    EXPECT_FALSE(paused.showNowPlaying);
    EXPECT_TRUE(paused.pauseDuringGames);
    EXPECT_TRUE(user.bar);
    EXPECT_TRUE(user.trayHost);
    EXPECT_TRUE(user.showNowPlaying);
}

TEST(GamePauseTest, ShellTrayHostOrderStopsBeforeChromeAndStartsAfterChrome)
{
    const auto pauseOrder = PlanShellTrayHostOrder(false);
    EXPECT_TRUE(pauseOrder.stopBeforeChrome);
    EXPECT_FALSE(pauseOrder.startAfterChrome);

    const auto resumeOrder = PlanShellTrayHostOrder(true);
    EXPECT_FALSE(resumeOrder.stopBeforeChrome);
    EXPECT_TRUE(resumeOrder.startAfterChrome);
}

TEST(GamePauseTest, TryRegisterTrayIconFallsBackToModifyWhenAlreadyOwnedByExplorer)
{
    bool modified = false;
    bool modifyCalled = false;
    EXPECT_TRUE(TryRegisterTrayIcon([] { return true; },
                                    [&] {
                                        modifyCalled = true;
                                        return true;
                                    },
                                    &modified));
    EXPECT_FALSE(modifyCalled);
    EXPECT_FALSE(modified);

    modifyCalled = false;
    EXPECT_TRUE(TryRegisterTrayIcon([] { return false; },
                                    [&] {
                                        modifyCalled = true;
                                        return true;
                                    },
                                    &modified));
    EXPECT_TRUE(modifyCalled);
    EXPECT_TRUE(modified);

    EXPECT_FALSE(TryRegisterTrayIcon([] { return false; }, [] { return false; }, &modified));
    EXPECT_FALSE(modified);
}

TEST(GamePauseTest, ExcludesStoreLaunchersWhileRecognizingStoreGames)
{
    EXPECT_TRUE(IsExcludedStoreAppPath(LR"(C:\Program Files (x86)\Epic Games\Launcher\Portal\Binaries\Win64\EpicGamesLauncher.exe)"));
    EXPECT_TRUE(IsExcludedStoreAppPath(LR"(C:\Program Files (x86)\Epic Games\Epic Online Services\ManagedArtifacts\EOS.exe)"));
    EXPECT_TRUE(IsExcludedStoreAppPath(LR"(D:\Epic Games\DirectXRedist\DXSETUP.exe)"));
    EXPECT_TRUE(IsExcludedStoreAppPath(LR"(D:\Riot Games\Riot Client\RiotClientUx.exe)"));
    EXPECT_TRUE(IsExcludedStoreAppPath(LR"(D:\SteamLibrary\steamapps\common\wallpaper_engine\wallpaper64.exe)"));
    EXPECT_TRUE(IsExcludedStoreAppPath(LR"(D:\SteamLibrary\steamapps\common\Steamworks Shared\_CommonRedist\vcredist.exe)"));

    EXPECT_FALSE(IsStoreGamePath(LR"(C:\Program Files (x86)\Epic Games\Launcher\Portal\Binaries\Win64\EpicGamesLauncher.exe)"));
    EXPECT_FALSE(IsStoreGamePath(LR"(D:\Riot Games\Riot Client\RiotClientServices.exe)"));

    EXPECT_TRUE(IsStoreGamePath(LR"(D:\Games\Epic Games\Fortnite\FortniteGame\Binaries\Win64\FortniteClient-Win64-Shipping.exe)"));
    EXPECT_TRUE(IsStoreGamePath(LR"(D:\Riot Games\VALORANT\live\VALORANT.exe)"));
    EXPECT_TRUE(IsStoreGamePath(LR"(D:\Download App\Steam\steamapps\common\Muck\Muck.exe)"));
    EXPECT_TRUE(IsStoreGamePath(LR"(C:\XboxGames\Halo Infinite\Content\game.exe)"));
}

TEST(GamePauseTest, EngineWindowClassesMatchRegardlessOfCase)
{
    const wchar_t* classes[] = {L"UnityWndClass", L"UnrealWindow", L"RiotWindowClass", L"Valve001", L"SDL_app", L"GLFW30", L"LWJGL"};
    const auto asciiLower = [](std::wstring_view s) {
        std::wstring out(s);
        for (wchar_t& c : out)
            if (c >= L'A' && c <= L'Z')
                c = wchar_t(c + (L'a' - L'A'));
        return out;
    };
    const auto asciiUpper = [](std::wstring_view s) {
        std::wstring out(s);
        for (wchar_t& c : out)
            if (c >= L'a' && c <= L'z')
                c = wchar_t(c - (L'a' - L'A'));
        return out;
    };
    for (const wchar_t* name : classes) {
        EXPECT_TRUE(IsGameEngineClass(name)) << name;
        EXPECT_TRUE(IsGameEngineClass(asciiLower(name))) << name;
        EXPECT_TRUE(IsGameEngineClass(asciiUpper(name))) << name;
    }
    EXPECT_FALSE(IsGameEngineClass(L""));
    EXPECT_FALSE(IsGameEngineClass(L"UnityWndClas"));
    EXPECT_FALSE(IsGameEngineClass(L"UnityWndClassX"));
    EXPECT_FALSE(IsGameEngineClass(L"Chrome_WidgetWin_1"));
    EXPECT_FALSE(IsGameEngineClass(L"Progman"));
    EXPECT_FALSE(IsGameEngineClass(L"Shell_TrayWnd"));
}

TEST(GamePauseTest, BorderlessFullscreenRequiresMonitorBoundsAndNoFrame)
{
    const RECT monitor{0, 0, 1920, 1080};
    EXPECT_TRUE(IsBorderlessFullscreenBounds(monitor, monitor, WS_POPUP));
    EXPECT_TRUE(IsBorderlessFullscreenBounds(RECT{0, 0, 2560, 1440}, monitor, WS_POPUP));
    EXPECT_FALSE(IsBorderlessFullscreenBounds(monitor, monitor, WS_POPUP | WS_CAPTION));
    EXPECT_FALSE(IsBorderlessFullscreenBounds(monitor, monitor, WS_POPUP | WS_THICKFRAME));
    EXPECT_FALSE(IsBorderlessFullscreenBounds(monitor, monitor, WS_OVERLAPPEDWINDOW));
    EXPECT_FALSE(IsBorderlessFullscreenBounds(RECT{0, 0, 1920, 1040}, monitor, WS_POPUP));
    EXPECT_FALSE(IsBorderlessFullscreenBounds(RECT{100, 100, 1820, 980}, monitor, WS_POPUP));
}

TEST(GamePauseTest, NonGameFullscreenProcessesAreExcludedByStem)
{
    EXPECT_TRUE(IsNonGameFullscreenProcess(L"chrome"));
    EXPECT_TRUE(IsNonGameFullscreenProcess(L"chrome.exe"));
    EXPECT_TRUE(IsNonGameFullscreenProcess(L"c:\\program files\\google\\chrome\\chrome.exe"));
    EXPECT_TRUE(IsNonGameFullscreenProcess(L"d:\\apps\\vlc.exe"));
    EXPECT_TRUE(IsNonGameFullscreenProcess(L"c:\\program files\\microsoft office\\root\\office16\\powerpnt.exe"));
    EXPECT_TRUE(IsNonGameFullscreenProcess(L"c:\\windows\\system32\\zoom.exe"));
    EXPECT_FALSE(IsNonGameFullscreenProcess(L""));
    EXPECT_FALSE(IsNonGameFullscreenProcess(L"d:\\game\\public\\steam.exe"));
    EXPECT_FALSE(IsNonGameFullscreenProcess(L"d:\\games\\mygame\\mygame.exe"));
    EXPECT_FALSE(IsNonGameFullscreenProcess(L"chrome_helper.exe"));
}

TEST(GamePauseTest, BorderlessGameFullscreenCombinesClassBoundsAndProcess)
{
    const RECT monitor{0, 0, 1920, 1080};
    EXPECT_TRUE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP, L"UnityWndClass", false));
    EXPECT_TRUE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP, L"unitywndclass", false));
    EXPECT_TRUE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP, L"UNITYWNDCLASS", false));
    EXPECT_TRUE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP, L"UnrealWindow", false));
    EXPECT_FALSE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP, L"UnityWndClass", true));
    EXPECT_FALSE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP, L"Chrome_WidgetWin_1", false));
    EXPECT_FALSE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP | WS_CAPTION, L"UnityWndClass", false));
    EXPECT_FALSE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP | WS_THICKFRAME, L"UnityWndClass", false));
    EXPECT_FALSE(IsBorderlessGameFullscreen(RECT{0, 0, 1280, 720}, monitor, WS_POPUP, L"UnityWndClass", false));
    EXPECT_FALSE(IsBorderlessGameFullscreen(monitor, monitor, WS_POPUP, L"", false));
}

TEST(GamePauseTest, DeniedGamePidPollingThrottlesOutsideTimerTicks)
{
    GameWatchPollState poll{4242u, 10000};
    EXPECT_FALSE(ShouldAttemptGameProcessOpen(poll, 0, false, 4242u));
    EXPECT_TRUE(ShouldAttemptGameProcessOpen(poll, 0, false, 9999u));

    EXPECT_FALSE(ShouldPollGamePidLiveness(poll, 4242u, false, false, false, 10100));
    EXPECT_TRUE(ShouldPollGamePidLiveness(poll, 4242u, false, true, false, 10100));
    EXPECT_TRUE(ShouldPollGamePidLiveness(poll, 4242u, false, false, true, 10100));
    EXPECT_TRUE(ShouldPollGamePidLiveness(poll, 4242u, false, false, false, 10000 + kGameWatchDeniedPollMs));
    EXPECT_TRUE(ShouldPollGamePidLiveness(poll, 9999u, false, false, false, 10100));
    EXPECT_TRUE(ShouldPollGamePidLiveness(poll, 4242u, true, false, false, 10100));
}

} // namespace

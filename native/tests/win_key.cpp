#include "shell/win_key.h"

#include "shell/process_integrity.h"

#include <gtest/gtest.h>

using namespace atrium;

namespace {

bool Passed(WinKeyAction action) { return !action.swallow && !action.notify && !action.maskRelease; }

TEST(WinKeyTest, SoloWinAndCombinations)
{
    WinKeyState s;
    auto key = [&](DWORD vk, bool down, bool winDown, bool passThrough = false, bool modified = false, bool injected = false, bool alone = true,
                   bool numbers = true) { return StepWinKey(s, vk, down, winDown, passThrough, modified, injected, alone, numbers); };

    EXPECT_TRUE(Passed(key(VK_LWIN, true, false))) << "physical Win down passes";
    EXPECT_EQ(s.key, DWORD(VK_LWIN)) << "physical Win down passes";
    EXPECT_TRUE(Passed(key(VK_LWIN, true, true))) << "physical Win repeat passes";
    auto a = key(VK_LWIN, false, true);
    EXPECT_TRUE(a.notify) << "solo Win opens Atrium after a masked release";
    EXPECT_TRUE(a.maskRelease) << "solo Win opens Atrium after a masked release";
    EXPECT_EQ(s.key, 0u) << "solo Win opens Atrium after a masked release";

    for (const DWORD vk : {DWORD('V'), DWORD('E'), DWORD('L')}) {
        s = {};
        EXPECT_TRUE(Passed(key(VK_RWIN, true, false))) << "right Win down passes";
        EXPECT_TRUE(Passed(key(vk, true, true))) << "physical combination reaches downstream hooks";
        EXPECT_TRUE(Passed(key(vk, false, true))) << "physical combination reaches downstream hooks";
        EXPECT_TRUE(Passed(key(VK_RWIN, false, true))) << "combination release passes without opening Atrium";
    }

    s = {};
    key(VK_LWIN, true, false);
    EXPECT_TRUE(Passed(key(0xE8, true, true, false, false, true))) << "a clipboard hook can consume V and leave its mask key";
    EXPECT_TRUE(Passed(key(VK_LWIN, false, true))) << "clipboard hook mask cancels the solo Win action";

    s = {};
    key(VK_LWIN, true, false);
    key('L', true, true);
    key(VK_LWIN, true, false);
    a = key(VK_LWIN, false, true);
    EXPECT_TRUE(a.notify) << "lost Win+L release does not suppress the next solo tap";
    EXPECT_TRUE(a.maskRelease) << "lost Win+L release does not suppress the next solo tap";

    s = {};
    key(VK_LWIN, true, false);
    key(VK_RWIN, true, true);
    EXPECT_TRUE(Passed(key(VK_LWIN, false, true))) << "overlapping Windows keys remain native";
    EXPECT_TRUE(Passed(key(VK_RWIN, false, false))) << "overlapping Windows keys remain native";
}

TEST(WinKeyTest, DigitHotkeysAndPassThroughModes)
{
    WinKeyState s;
    auto key = [&](DWORD vk, bool down, bool winDown, bool passThrough = false, bool modified = false, bool injected = false, bool alone = true,
                   bool numbers = true) { return StepWinKey(s, vk, down, winDown, passThrough, modified, injected, alone, numbers); };

    key(VK_LWIN, true, false);
    auto a = key('1', true, true);
    EXPECT_TRUE(a.swallow) << "Win+1 invokes the pinned app once";
    EXPECT_TRUE(a.notify) << "Win+1 invokes the pinned app once";
    EXPECT_EQ(a.notifyParam, 1) << "Win+1 invokes the pinned app once";
    a = key('1', true, true);
    EXPECT_TRUE(a.swallow) << "digit repeats stay suppressed";
    EXPECT_FALSE(a.notify) << "digit repeats stay suppressed";
    a = key(VK_LWIN, false, true);
    EXPECT_TRUE(a.maskRelease) << "Win+digit masks the system menu without opening Atrium Start";
    EXPECT_FALSE(a.notify) << "Win+digit masks the system menu without opening Atrium Start";
    EXPECT_TRUE(key('1', false, false).swallow) << "digit release stays suppressed when Win is released first";

    s = {};
    key(VK_LWIN, true, false);
    EXPECT_TRUE(Passed(key('0', true, true, false, true))) << "modified Win+digit passes";
    EXPECT_TRUE(Passed(key(VK_LWIN, false, true))) << "modified chord release passes";

    s = {};
    key(VK_LWIN, true, false, true);
    EXPECT_TRUE(Passed(key('1', true, true))) << "higher integrity window receives the native chord";
    EXPECT_TRUE(Passed(key(VK_LWIN, false, true))) << "higher integrity window receives the native chord";

    s = {};
    key(VK_LWIN, true, false, false, false, false, false);
    EXPECT_TRUE(Passed(key(VK_LWIN, false, true, false, false, false, false))) << "digit-only mode forwards solo Win";

    s = {};
    EXPECT_TRUE(Passed(key(VK_LWIN, true, false, true))) << "passThrough Win down passes";
    a = key(VK_LWIN, false, true, true);
    EXPECT_FALSE(a.notify) << "passThrough solo Win tap passes through without opening Atrium Start";
    EXPECT_FALSE(a.maskRelease) << "passThrough solo Win tap passes through without opening Atrium Start";
    EXPECT_FALSE(a.swallow) << "passThrough solo Win tap passes through without opening Atrium Start";
}

TEST(WinKeyTest, IntegrityAndStartMenuProcessNames)
{
    EXPECT_FALSE(IsHigherIntegrityRid(SECURITY_MANDATORY_HIGH_RID, SECURITY_MANDATORY_HIGH_RID))
        << "same high integrity is not higher (UAC off / elevated Atrium)";
    EXPECT_TRUE(IsHigherIntegrityRid(SECURITY_MANDATORY_MEDIUM_RID, SECURITY_MANDATORY_HIGH_RID)) << "high integrity is higher than medium";
    EXPECT_TRUE(IsHigherIntegrityRid(SECURITY_MANDATORY_HIGH_RID, SECURITY_MANDATORY_SYSTEM_RID)) << "system integrity is higher than high";
    EXPECT_FALSE(IsHigherIntegrityRid(SECURITY_MANDATORY_HIGH_RID, SECURITY_MANDATORY_MEDIUM_RID)) << "medium integrity is not higher than high";

    for (const wchar_t* name : {L"StartMenuExperienceHost.exe", L"startmenuexperiencehost.exe", L"SearchHost.exe", L"SearchApp.exe", L"SearchUI.exe"})
        EXPECT_TRUE(IsSystemStartMenuProcessName(name)) << "recognizes system Start menu host process name";
    for (const wchar_t* name : {L"ShellExperienceHost.exe", L"explorer.exe", L"Atrium.exe", L""})
        EXPECT_FALSE(IsSystemStartMenuProcessName(name)) << "does not misclassify non-Start-menu process name";
}

TEST(WinKeyTest, ShortcutNotifyMapping)
{
    constexpr unsigned kAll = WinKeyShortcutSearch | WinKeyShortcutControlCenter | WinKeyShortcutQuickLinks | WinKeyShortcutTaskView;
    EXPECT_EQ(WinKeyShortcutNotify('S', kAll), kWinKeyNotifySearch);
    EXPECT_EQ(WinKeyShortcutNotify('A', kAll), kWinKeyNotifyControlCenter);
    EXPECT_EQ(WinKeyShortcutNotify('X', kAll), kWinKeyNotifyQuickLinks);
    EXPECT_EQ(WinKeyShortcutNotify(VK_TAB, kAll), kWinKeyNotifyTaskView);
    EXPECT_EQ(WinKeyShortcutNotify('S', 0), WPARAM(0)) << "no switch, no shortcut";
    EXPECT_EQ(WinKeyShortcutNotify(VK_TAB, WinKeyShortcutSearch), WPARAM(0)) << "each key needs its own switch";
    for (const DWORD vk : {DWORD('D'), DWORD('E'), DWORD('L'), DWORD('R'), DWORD(VK_SPACE), DWORD('1')})
        EXPECT_EQ(WinKeyShortcutNotify(vk, kAll), WPARAM(0)) << "keys Atrium leaves to Windows stay native";
}

TEST(WinKeyTest, LetterShortcutsOpenTheirOwnSurface)
{
    constexpr unsigned kAll = WinKeyShortcutSearch | WinKeyShortcutControlCenter | WinKeyShortcutQuickLinks | WinKeyShortcutTaskView;
    WinKeyState s;
    auto key = [&](DWORD vk, bool down, bool winDown, unsigned shortcuts = 0, bool passThrough = false, bool modified = false, bool injected = false,
                   bool alone = true, bool numbers = true) {
        return StepWinKey(s, vk, down, winDown, passThrough, modified, injected, alone, numbers, shortcuts);
    };

    struct Case {
        DWORD vk;
        WPARAM notify;
    };
    for (const Case& c : {Case{'S', kWinKeyNotifySearch}, Case{'A', kWinKeyNotifyControlCenter}, Case{'X', kWinKeyNotifyQuickLinks},
                          Case{VK_TAB, kWinKeyNotifyTaskView}}) {
        s = {};
        key(VK_LWIN, true, false, kAll);
        WinKeyAction a = key(c.vk, true, true, kAll);
        EXPECT_TRUE(a.swallow) << "the shortcut key never reaches Windows";
        EXPECT_TRUE(a.notify) << "the shortcut opens Atrium's surface";
        EXPECT_EQ(a.notifyParam, c.notify) << "the shortcut opens its own surface";

        a = key(c.vk, true, true, kAll);
        EXPECT_TRUE(a.swallow) << "a key repeat stays suppressed";
        EXPECT_FALSE(a.notify) << "a key repeat does not toggle the surface again";

        a = key(VK_LWIN, false, true, kAll);
        EXPECT_TRUE(a.maskRelease) << "the Win release is masked so the native Start menu stays away";
        EXPECT_FALSE(a.notify) << "the Win release does not open Atrium's Start menu";
        EXPECT_TRUE(key(c.vk, false, false, kAll).swallow) << "the key release stays suppressed after Win went up";
    }

    // Releasing the letter before Win still masks the release.
    s = {};
    key(VK_LWIN, true, false, kAll);
    key('S', true, true, kAll);
    EXPECT_TRUE(key('S', false, true, kAll).swallow) << "the letter's own release stays suppressed";
    WinKeyAction a = key(VK_LWIN, false, true, kAll);
    EXPECT_TRUE(a.maskRelease) << "Win released after the letter still masks the native menu";
    EXPECT_FALSE(a.notify) << "and does not open Atrium's Start menu";
}

TEST(WinKeyTest, LetterShortcutsYieldToEveryPassThrough)
{
    constexpr unsigned kAll = WinKeyShortcutSearch | WinKeyShortcutControlCenter | WinKeyShortcutQuickLinks | WinKeyShortcutTaskView;
    WinKeyState s;
    auto key = [&](DWORD vk, bool down, bool winDown, unsigned shortcuts = 0, bool passThrough = false, bool modified = false, bool injected = false,
                   bool alone = true, bool numbers = true) {
        return StepWinKey(s, vk, down, winDown, passThrough, modified, injected, alone, numbers, shortcuts);
    };

    s = {};
    key(VK_LWIN, true, false, 0);
    EXPECT_TRUE(Passed(key('S', true, true, 0))) << "without the switch the chord reaches Windows";

    s = {};
    key(VK_LWIN, true, false, kAll);
    EXPECT_TRUE(Passed(key('S', true, true, kAll, false, true))) << "a modifier leaves the chord to Windows";

    s = {};
    key(VK_LWIN, true, false, kAll, true);
    EXPECT_TRUE(Passed(key('S', true, true, kAll, true))) << "a higher integrity window receives the native chord";

    s = {};
    key(VK_LWIN, true, false, kAll);
    EXPECT_TRUE(Passed(key('S', true, true, kAll, false, false, true))) << "an injected key is not a shortcut";

    // The standalone hook keeps them working while solo Win and Win + digits are both off.
    s = {};
    key(VK_LWIN, true, false, kAll, false, false, false, false, false);
    WinKeyAction a = key('S', true, true, kAll, false, false, false, false, false);
    EXPECT_TRUE(a.swallow) << "the shortcut works with solo Win and digits off";
    EXPECT_EQ(a.notifyParam, kWinKeyNotifySearch);

    // Only the enabled switches are taken over.
    s = {};
    key(VK_LWIN, true, false, WinKeyShortcutSearch);
    a = key('S', true, true, WinKeyShortcutSearch);
    EXPECT_TRUE(a.notify) << "the enabled switch takes its key";
    s = {};
    key(VK_LWIN, true, false, WinKeyShortcutSearch);
    EXPECT_TRUE(Passed(key('A', true, true, WinKeyShortcutSearch))) << "a switch that is off leaves its key to Windows";
}

} // namespace

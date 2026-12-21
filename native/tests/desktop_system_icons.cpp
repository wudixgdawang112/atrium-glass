// Hiding the five desktop system icons through Explorer's per-user switch: only icons that are not
// already hidden change, ClassicStartPanel is never created, restore deletes originally missing
// values, and one undo token restores both the imported shortcuts and the icon visibility.
#include "notice.h"
#include "notice_actions.h"
#include "shell/desktop_shortcut.h"
#include "shell/desktop_system_icons.h"

#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace atrium {
namespace {

std::wstring Join(const std::wstring& base, const wchar_t* child) { return base + L"\\" + child; }

void RemoveTree(const std::wstring& dir)
{
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                continue;
            const std::wstring child = dir + L"\\" + fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                RemoveTree(child);
            else {
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child.c_str());
            }
        } while (FindNextFileW(find, &fd) != FALSE);
        FindClose(find);
    }
    RemoveDirectoryW(dir.c_str());
}

struct TempDir {
    std::wstring path;

    TempDir()
    {
        wchar_t base[MAX_PATH]{};
        GetTempPathW(MAX_PATH, base);
        path = std::wstring(base) + L"atrium_sysicons_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
        CreateDirectoryW(path.c_str(), nullptr);
    }
    ~TempDir() { RemoveTree(path); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

struct TempRegistry {
    static inline uint64_t counter = 0;
    std::wstring root;
    std::wstring key;

    TempRegistry()
    {
        root = L"Software\\AtriumTests\\sysicons_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L"_" +
               std::to_wstring(++counter);
        key = Join(root, L"HideDesktopIcons");
    }
    ~TempRegistry() { RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str()); }
    TempRegistry(const TempRegistry&) = delete;
    TempRegistry& operator=(const TempRegistry&) = delete;

    std::wstring Path(const wchar_t* child) const { return Join(key, child); }
};

bool KeyExists(const std::wstring& path)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    RegCloseKey(key);
    return true;
}

void CreateKey(const std::wstring& path)
{
    HKEY key = nullptr;
    ASSERT_EQ(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &key, nullptr), ERROR_SUCCESS);
    RegCloseKey(key);
}

void WriteDword(const std::wstring& keyPath, const wchar_t* name, DWORD value)
{
    HKEY key = nullptr;
    ASSERT_EQ(RegOpenKeyExW(HKEY_CURRENT_USER, keyPath.c_str(), 0, KEY_SET_VALUE, &key), ERROR_SUCCESS);
    const LSTATUS status = RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    ASSERT_EQ(status, ERROR_SUCCESS);
}

std::optional<DWORD> QueryDword(const std::wstring& keyPath, const wchar_t* name)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, keyPath.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return std::nullopt;
    DWORD type = 0;
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(&value), &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(DWORD))
        return std::nullopt;
    return value;
}

void ExpectDword(const std::wstring& keyPath, const wchar_t* name, DWORD expected)
{
    const std::optional<DWORD> value = QueryDword(keyPath, name);
    ASSERT_TRUE(value.has_value()) << name;
    EXPECT_EQ(*value, expected) << name;
}

void ExpectMissing(const std::wstring& keyPath, const wchar_t* name) { EXPECT_FALSE(QueryDword(keyPath, name).has_value()) << name; }

bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

void TouchFile(const std::wstring& path)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
}

} // namespace

TEST(DesktopSystemIcons, HideOnlyVisibleIconsAndRestoreExactState)
{
    TempRegistry reg;
    const std::wstring newKey = reg.Path(desktop_system_icons::kNewStartPanel);
    const std::wstring classicKey = reg.Path(desktop_system_icons::kClassicStartPanel);
    CreateKey(newKey);
    const std::vector<desktop_system_icons::SystemIcon>& icons = desktop_system_icons::SystemIcons();
    ASSERT_EQ(icons.size(), 5u);
    // Four icons are already hidden; the Recycle Bin has no value at all, as on the user's desktop.
    for (size_t i = 0; i + 1 < icons.size(); ++i)
        WriteDword(newKey, icons[i].clsid, 1);
    ExpectMissing(newKey, icons.back().clsid);

    const desktop_system_icons::HideResult result = desktop_system_icons::HideSystemIcons({reg.key, false});
    ASSERT_TRUE(result.succeeded);
    EXPECT_TRUE(result.changed);
    EXPECT_TRUE(result.verified);
    EXPECT_FALSE(result.shellRefreshed);
    EXPECT_EQ(result.hidden, 1u);
    EXPECT_EQ(result.alreadyHidden, 4u);
    for (const auto& icon : icons)
        ExpectDword(newKey, icon.clsid, 1);
    EXPECT_FALSE(KeyExists(classicKey)) << "ClassicStartPanel must never be created";

    ASSERT_TRUE(desktop_system_icons::RestoreSystemIcons(result.snapshot, false));
    for (size_t i = 0; i + 1 < icons.size(); ++i)
        ExpectDword(newKey, icons[i].clsid, 1);
    // A missing value is deleted on undo instead of being left as 0.
    ExpectMissing(newKey, icons.back().clsid);
    EXPECT_FALSE(KeyExists(classicKey));
}

TEST(DesktopSystemIcons, ClassicStartPanelIsUpdatedOnlyWhenPresentAndRestored)
{
    TempRegistry reg;
    const std::wstring newKey = reg.Path(desktop_system_icons::kNewStartPanel);
    const std::wstring classicKey = reg.Path(desktop_system_icons::kClassicStartPanel);
    CreateKey(newKey);
    CreateKey(classicKey);
    const auto& icons = desktop_system_icons::SystemIcons();
    for (size_t i = 0; i + 1 < icons.size(); ++i) {
        WriteDword(newKey, icons[i].clsid, 1);
        WriteDword(classicKey, icons[i].clsid, 1);
    }
    WriteDword(classicKey, icons.back().clsid, 0);

    const desktop_system_icons::HideResult result = desktop_system_icons::HideSystemIcons({reg.key, false});
    ASSERT_TRUE(result.succeeded);
    EXPECT_EQ(result.hidden, 1u);
    EXPECT_EQ(result.alreadyHidden, 4u);
    for (const auto& icon : icons) {
        ExpectDword(newKey, icon.clsid, 1);
        ExpectDword(classicKey, icon.clsid, 1);
    }

    ASSERT_TRUE(desktop_system_icons::RestoreSystemIcons(result.snapshot, false));
    for (size_t i = 0; i + 1 < icons.size(); ++i) {
        ExpectDword(newKey, icons[i].clsid, 1);
        ExpectDword(classicKey, icons[i].clsid, 1);
    }
    ExpectMissing(newKey, icons.back().clsid);
    ExpectDword(classicKey, icons.back().clsid, 0);
}

TEST(DesktopSystemIcons, AlreadyHiddenIconsAreLeftAlone)
{
    TempRegistry reg;
    const std::wstring newKey = reg.Path(desktop_system_icons::kNewStartPanel);
    CreateKey(newKey);
    const auto& icons = desktop_system_icons::SystemIcons();
    for (const auto& icon : icons)
        WriteDword(newKey, icon.clsid, 1);

    const desktop_system_icons::HideResult result = desktop_system_icons::HideSystemIcons({reg.key, false});
    ASSERT_TRUE(result.succeeded);
    EXPECT_FALSE(result.changed);
    EXPECT_TRUE(result.verified);
    EXPECT_EQ(result.hidden, 0u);
    EXPECT_EQ(result.alreadyHidden, 5u);
    ASSERT_TRUE(desktop_system_icons::RestoreSystemIcons(result.snapshot, false));
    for (const auto& icon : icons)
        ExpectDword(newKey, icon.clsid, 1);
}

TEST(DesktopSystemIcons, CreatesMissingNewStartPanelAndRestoresByRemovingIt)
{
    TempRegistry reg;
    const std::wstring newKey = reg.Path(desktop_system_icons::kNewStartPanel);
    const std::wstring classicKey = reg.Path(desktop_system_icons::kClassicStartPanel);
    ASSERT_FALSE(KeyExists(newKey));

    const desktop_system_icons::HideResult result = desktop_system_icons::HideSystemIcons({reg.key, false});
    ASSERT_TRUE(result.succeeded);
    EXPECT_TRUE(result.changed);
    EXPECT_EQ(result.hidden, 5u);
    EXPECT_EQ(result.alreadyHidden, 0u);
    for (const auto& icon : desktop_system_icons::SystemIcons())
        ExpectDword(newKey, icon.clsid, 1);
    EXPECT_FALSE(KeyExists(classicKey));

    ASSERT_TRUE(desktop_system_icons::RestoreSystemIcons(result.snapshot, false));
    EXPECT_FALSE(KeyExists(newKey)) << "the key created by the hide is removed again";
    EXPECT_FALSE(KeyExists(classicKey));
}

TEST(DesktopSystemIcons, ImportWithHideUndoesShortcutsAndSystemIconsTogether)
{
    TempRegistry reg;
    const std::wstring newKey = reg.Path(desktop_system_icons::kNewStartPanel);
    const std::wstring classicKey = reg.Path(desktop_system_icons::kClassicStartPanel);
    CreateKey(newKey);
    const auto& icons = desktop_system_icons::SystemIcons();
    for (size_t i = 0; i + 1 < icons.size(); ++i)
        WriteDword(newKey, icons[i].clsid, 1);

    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring target = temp.path + L"\\Game.exe";
    TouchFile(target);
    const std::wstring shortcutPath = desktop + L"\\Game.lnk";
    desktop_shortcut::ShortcutInfo info;
    info.path = shortcutPath;
    info.fileName = L"Game.lnk";
    info.name = L"Game";
    info.target = target;
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(info, shortcutPath));
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};

    desktop_shortcut::ShortcutImportOptions options;
    options.hideSystemIcons = true;
    options.systemIcons = {reg.key, false};
    const desktop_shortcut::ShortcutImportOutcome outcome = desktop_shortcut::RunDesktopShortcutImport(
        dirs, [](const std::wstring&) { return false; }, [](size_t) { return true; }, [](const std::vector<desktop_shortcut::ShortcutInfo>&) { return true; },
        options);
    EXPECT_EQ(outcome.added, 1u);
    ASSERT_EQ(outcome.moved.size(), 1u);
    EXPECT_TRUE(outcome.systemIconsRequested);
    EXPECT_TRUE(outcome.systemIconsChanged);
    EXPECT_EQ(outcome.hiddenSystemIcons, 1u);
    EXPECT_EQ(outcome.alreadyHiddenSystemIcons, 4u);
    ASSERT_FALSE(outcome.undoToken.empty());
    EXPECT_FALSE(Exists(shortcutPath));
    for (const auto& icon : icons)
        ExpectDword(newKey, icon.clsid, 1);
    EXPECT_FALSE(KeyExists(classicKey));

    const NoticeText text = FormatLaunchpadImportNotice(outcome.added, outcome.existing, outcome.skipped, !outcome.undoToken.empty(), outcome.hiddenSystemIcons,
                                                        outcome.alreadyHiddenSystemIcons);
    EXPECT_NE(text.body.find(L"Hidden system icons: 1 (4 already hidden)"), std::wstring::npos);
    EXPECT_NE(text.body.find(L"Revert"), std::wstring::npos);

    ASSERT_TRUE(desktop_shortcut::UndoByToken(outcome.undoToken)) << "one Revert restores the shortcuts and the system icons";
    EXPECT_TRUE(Exists(shortcutPath));
    desktop_shortcut::ShortcutInfo restored;
    EXPECT_TRUE(desktop_shortcut::ReadDesktopShortcut(shortcutPath, dirs, restored));
    for (size_t i = 0; i + 1 < icons.size(); ++i)
        ExpectDword(newKey, icons[i].clsid, 1);
    ExpectMissing(newKey, icons.back().clsid);
    EXPECT_FALSE(KeyExists(classicKey));
    EXPECT_FALSE(desktop_shortcut::UndoByToken(outcome.undoToken)) << "an undo token is spent once";
}

TEST(DesktopSystemIcons, ImportOnlyLeavesSystemIconsAlone)
{
    TempRegistry reg;
    const std::wstring newKey = reg.Path(desktop_system_icons::kNewStartPanel);
    CreateKey(newKey);
    const auto& icons = desktop_system_icons::SystemIcons();
    for (size_t i = 0; i + 1 < icons.size(); ++i)
        WriteDword(newKey, icons[i].clsid, 1);

    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    const desktop_shortcut::ShortcutImportOutcome outcome = desktop_shortcut::RunDesktopShortcutImport(
        dirs, [](const std::wstring&) { return false; }, [](size_t) { return true; }, [](const std::vector<desktop_shortcut::ShortcutInfo>&) { return true; });
    EXPECT_FALSE(outcome.systemIconsRequested);
    EXPECT_FALSE(outcome.systemIconsChanged);
    EXPECT_EQ(outcome.hiddenSystemIcons, 0u);
    EXPECT_TRUE(outcome.undoToken.empty());
    for (size_t i = 0; i + 1 < icons.size(); ++i)
        ExpectDword(newKey, icons[i].clsid, 1);
    ExpectMissing(newKey, icons.back().clsid);
    EXPECT_FALSE(KeyExists(reg.Path(desktop_system_icons::kClassicStartPanel)));
}

TEST(DesktopSystemIcons, ImportNoticeNamesHiddenSystemIcons)
{
    const NoticeText plain = FormatLaunchpadImportNotice(2, 1, 0, true);
    EXPECT_EQ(plain.body.find(L"Hidden system icons"), std::wstring::npos) << "the import-only action keeps its wording";

    const NoticeText linked = FormatLaunchpadImportNotice(2, 1, 0, true, 1, 4);
    EXPECT_NE(linked.body.find(L"Hidden system icons: 1 (4 already hidden)"), std::wstring::npos);
    EXPECT_NE(linked.body.find(L"Revert"), std::wstring::npos);

    const NoticeText five = FormatLaunchpadImportNotice(0, 0, 0, true, 5, 0);
    EXPECT_EQ(five.title, L"No shortcuts found");
    EXPECT_NE(five.body.find(L"Hidden system icons: 5"), std::wstring::npos);
    EXPECT_EQ(five.body.find(L"already hidden"), std::wstring::npos);
    EXPECT_NE(five.body.find(L"Revert"), std::wstring::npos);

    const NoticeText noUndo = FormatLaunchpadImportNotice(0, 0, 0, false, 0, 5);
    EXPECT_NE(noUndo.body.find(L"Hidden system icons: 0 (5 already hidden)"), std::wstring::npos);
    EXPECT_EQ(noUndo.body.find(L"Revert"), std::wstring::npos);
}

} // namespace atrium

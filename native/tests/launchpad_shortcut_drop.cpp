// Launchpad desktop-shortcut drops: drop placement, desktop/.lnk/target rules, shortcut round-trips,
// target-key de-duplication, direct calls of the IDropTarget::Drop processing with a synthetic CF_HDROP
// data object, and the undo fallback that rebuilds a .lnk.
#include "notice.h"
#include "notice_actions.h"
#include "shell/app_catalog.h"
#include "shell/desktop_shortcut.h"
#include "shell/launchpad_order.h"
#include "shell/system_search.h"
#include "ui/launchpad_model.h"

#include <gtest/gtest.h>

#include <windows.h>
#include <objidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <winrt/base.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <string>
#include <utility>
#include <vector>

namespace atrium {
namespace {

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
        path = std::wstring(base) + L"atrium_lp_drop_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
        CreateDirectoryW(path.c_str(), nullptr);
    }
    ~TempDir() { RemoveTree(path); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

void TouchFile(const std::wstring& path)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
}

bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

void WriteBytes(const std::wstring& path, const std::vector<uint8_t>& bytes)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(file, INVALID_HANDLE_VALUE);
    DWORD written = 0;
    const BOOL ok = WriteFile(file, bytes.data(), DWORD(bytes.size()), &written, nullptr);
    CloseHandle(file);
    ASSERT_TRUE(ok);
    ASSERT_EQ(written, DWORD(bytes.size()));
}

std::vector<uint8_t> ToMultiByte(UINT codePage, const std::wstring& text)
{
    const int needed = WideCharToMultiByte(codePage, 0, text.c_str(), int(text.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
        return {};
    std::vector<uint8_t> out(static_cast<size_t>(needed));
    WideCharToMultiByte(codePage, 0, text.c_str(), int(text.size()), reinterpret_cast<char*>(out.data()), needed, nullptr, nullptr);
    return out;
}

std::vector<uint8_t> ToUtf16Le(const std::wstring& text, bool bom)
{
    std::vector<uint8_t> out;
    if (bom) {
        out.push_back(0xFF);
        out.push_back(0xFE);
    }
    for (const wchar_t ch : text) {
        out.push_back(uint8_t(ch & 0xFF));
        out.push_back(uint8_t(ch >> 8));
    }
    return out;
}

std::wstring UrlFileText(const std::wstring& url, const std::wstring& iconFile, int iconIndex)
{
    std::wstring text = L"[{000214A0-0000-0000-C000-000000000046}]\r\nProp3=19,0\r\n[InternetShortcut]\r\nIDList=\r\nIconIndex=";
    text += std::to_wstring(iconIndex);
    text += L"\r\nURL=" + url + L"\r\n";
    if (!iconFile.empty())
        text += L"IconFile=" + iconFile + L"\r\n";
    return text;
}

desktop_shortcut::ShortcutInfo SampleShortcut(const std::wstring& lnkPath, const std::wstring& target, const std::wstring& workDir)
{
    desktop_shortcut::ShortcutInfo info;
    info.path = lnkPath;
    info.fileName = L"Test Game.lnk";
    info.name = L"Test Game";
    info.target = target;
    info.arguments = L"-windowed --profile \"Test User\"";
    info.workingDirectory = workDir;
    info.iconPath = target;
    info.iconIndex = 3;
    info.description = L"Launch test game";
    info.showCmd = SW_SHOWNORMAL;
    return info;
}

// A minimal IDataObject holding one CF_HDROP format: the direct input of IDropTarget::Drop without a mouse.
class SyntheticFileDrop : public winrt::implements<SyntheticFileDrop, IDataObject> {
public:
    explicit SyntheticFileDrop(std::vector<std::wstring> paths) : paths_(std::move(paths)) {}

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) noexcept override
    {
        if (!format || !medium)
            return E_INVALIDARG;
        if (format->cfFormat != CF_HDROP || format->dwAspect != DVASPECT_CONTENT || (format->tymed & TYMED_HGLOBAL) == 0)
            return DV_E_FORMATETC;
        size_t chars = 1;
        for (const std::wstring& path : paths_)
            chars += path.size() + 1;
        const SIZE_T bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (!memory)
            return E_OUTOFMEMORY;
        auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
        if (!drop) {
            GlobalFree(memory);
            return E_OUTOFMEMORY;
        }
        drop->pFiles = sizeof(DROPFILES);
        drop->fWide = TRUE;
        auto* out = reinterpret_cast<wchar_t*>(reinterpret_cast<uint8_t*>(drop) + sizeof(DROPFILES));
        for (const std::wstring& path : paths_) {
            std::memcpy(out, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
            out += path.size() + 1;
        }
        GlobalUnlock(memory);
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        medium->pUnkForRelease = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) noexcept override
    {
        if (!format)
            return E_INVALIDARG;
        return format->cfFormat == CF_HDROP && format->dwAspect == DVASPECT_CONTENT && (format->tymed & TYMED_HGLOBAL) != 0 ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC*) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD, IEnumFORMATETC**) noexcept override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) noexcept override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) noexcept override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) noexcept override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    std::vector<std::wstring> paths_;
};

struct DropRun {
    desktop_shortcut::ShortcutDropOutcome outcome;
    std::vector<desktop_shortcut::ShortcutInfo> added;
    bool addCalled = false;
    bool canAddCalled = false;
};

DropRun RunDirectDrop(const std::vector<std::wstring>& paths, const desktop_shortcut::DesktopDirs& dirs, const std::vector<std::wstring>& existingKeys,
                      size_t maxNew = 32)
{
    winrt::com_ptr<SyntheticFileDrop> data = winrt::make_self<SyntheticFileDrop>(paths);
    DropRun run;
    run.outcome = desktop_shortcut::RunDesktopShortcutDrop(
        data.get(), dirs, [&](const std::wstring& key) { return std::ranges::find(existingKeys, key) != existingKeys.end(); },
        [&](size_t newCount) {
            run.canAddCalled = true;
            return newCount <= maxNew;
        },
        [&](const std::vector<desktop_shortcut::ShortcutInfo>& added) {
            run.addCalled = true;
            run.added = added;
            return true;
        });
    return run;
}

} // namespace

TEST(LaunchpadShortcutDrop, DropPlacement)
{
    // On a grid cell: that index on the page; past the last tile: appended.
    EXPECT_EQ(ComputeLaunchpadDropIndex(0, 35, 4, 10), 4);
    EXPECT_EQ(ComputeLaunchpadDropIndex(0, 35, 20, 10), 10);
    EXPECT_EQ(ComputeLaunchpadDropIndex(1, 35, 2, 60), 37);
    // Off the grid: the end of the current page.
    EXPECT_EQ(ComputeLaunchpadDropIndex(0, 35, -1, 10), 10);
    EXPECT_EQ(ComputeLaunchpadDropIndex(0, 35, -1, 40), 35);
    EXPECT_EQ(ComputeLaunchpadDropIndex(1, 35, -1, 40), 40);
    EXPECT_EQ(ComputeLaunchpadDropIndex(0, 35, 0, 0), 0);
}

TEST(LaunchpadShortcutDrop, DesktopRules)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    const std::wstring publicDesktop = temp.path + L"\\PublicDesktop";
    const std::wstring sub = desktop + L"\\Sub";
    CreateDirectoryW(desktop.c_str(), nullptr);
    CreateDirectoryW(publicDesktop.c_str(), nullptr);
    CreateDirectoryW(sub.c_str(), nullptr);
    TouchFile(temp.path + L"\\app.exe");
    TouchFile(desktop + L"\\notes.txt");
    CreateDirectoryW((desktop + L"\\Folder.lnk").c_str(), nullptr);
    const desktop_shortcut::DesktopDirs dirs{desktop, publicDesktop};

    const desktop_shortcut::ShortcutInfo sample = SampleShortcut(desktop + L"\\Test Game.lnk", temp.path + L"\\app.exe", temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(sample, sample.path));
    const std::wstring publicLnk = publicDesktop + L"\\Shared.lnk";
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(sample, publicLnk));
    const std::wstring subLnk = sub + L"\\Deep.lnk";
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(sample, subLnk));
    const std::wstring outsideLnk = temp.path + L"\\Outside.lnk";
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(sample, outsideLnk));

    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(sample.path, dirs), desktop_shortcut::DropRejection::None);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(publicLnk, dirs), desktop_shortcut::DropRejection::None);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(subLnk, dirs), desktop_shortcut::DropRejection::NotDesktop);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(outsideLnk, dirs), desktop_shortcut::DropRejection::NotDesktop);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(desktop + L"\\notes.txt", dirs), desktop_shortcut::DropRejection::NotShortcut);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(desktop + L"\\Folder.lnk", dirs), desktop_shortcut::DropRejection::IsFolder);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(desktop + L"\\Missing.lnk", dirs), desktop_shortcut::DropRejection::Missing);

    desktop_shortcut::ShortcutInfo parsed;
    desktop_shortcut::DropRejection why = desktop_shortcut::DropRejection::None;
    EXPECT_FALSE(desktop_shortcut::ReadDesktopShortcut(subLnk, dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::NotDesktop);
    EXPECT_FALSE(desktop_shortcut::ReadDesktopShortcut(desktop + L"\\notes.txt", dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::NotShortcut);
    EXPECT_FALSE(desktop_shortcut::ReadDesktopShortcut(desktop + L"\\Folder.lnk", dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::IsFolder);

    const std::wstring brokenLnk = desktop + L"\\Broken.lnk";
    desktop_shortcut::ShortcutInfo broken = SampleShortcut(brokenLnk, temp.path + L"\\gone.exe", temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(broken, brokenLnk));
    EXPECT_FALSE(desktop_shortcut::ReadDesktopShortcut(brokenLnk, dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::InvalidTarget);

    EXPECT_FALSE(desktop_shortcut::HasLnkExtension(L".lnk"));
    EXPECT_TRUE(desktop_shortcut::HasLnkExtension(L"a.LNK"));
    EXPECT_FALSE(desktop_shortcut::HasLnkExtension(L"a.lnk.txt"));
    EXPECT_TRUE(desktop_shortcut::HasLnkExtension(L"dir\\a.lnk"));
}

TEST(LaunchpadShortcutDrop, ShortcutRoundTripAndTargetKey)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    TouchFile(temp.path + L"\\App.exe");
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    desktop_shortcut::ShortcutInfo original = SampleShortcut(desktop + L"\\Test Game.lnk", temp.path + L"\\App.exe", temp.path);
    original.aumid = L"Test.Game.123";
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(original, original.path));

    desktop_shortcut::ShortcutInfo parsed;
    desktop_shortcut::DropRejection why = desktop_shortcut::DropRejection::None;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(original.path, dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::None);
    EXPECT_EQ(parsed.target, original.target);
    EXPECT_EQ(parsed.arguments, original.arguments) << "arguments must survive parsing";
    EXPECT_EQ(parsed.workingDirectory, original.workingDirectory);
    EXPECT_EQ(parsed.iconPath, original.iconPath);
    EXPECT_EQ(parsed.iconIndex, original.iconIndex);
    EXPECT_EQ(parsed.description, original.description);
    EXPECT_EQ(parsed.aumid, original.aumid);
    EXPECT_EQ(parsed.fileName, L"Test Game.lnk");

    const std::wstring upper = desktop_shortcut::TargetKey(temp.path + L"\\App.exe");
    std::wstring mixed = temp.path + L"/APP.EXE";
    for (wchar_t& ch : mixed)
        ch = static_cast<wchar_t>(std::towupper(static_cast<wint_t>(ch)));
    EXPECT_EQ(upper, desktop_shortcut::TargetKey(mixed));
    const std::wstring systemRoot = desktop_shortcut::ExpandEnvironment(L"%SystemRoot%");
    EXPECT_EQ(desktop_shortcut::TargetKey(L"%SystemRoot%\\System32\\cmd.exe"), desktop_shortcut::TargetKey(systemRoot + L"\\System32\\CMD.EXE"));
}

TEST(LaunchpadShortcutDrop, DirectDropAddsNewShortcutWithArgumentsAndUndoRestores)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring target = temp.path + L"\\Game.exe";
    TouchFile(target);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    desktop_shortcut::ShortcutInfo sample = SampleShortcut(desktop + L"\\Test Game.lnk", target, temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(sample, sample.path));

    const DropRun run = RunDirectDrop({sample.path}, dirs, {});
    ASSERT_TRUE(run.outcome.succeeded);
    EXPECT_EQ(run.outcome.plan.kind, desktop_shortcut::ShortcutDropKind::Add);
    EXPECT_EQ(run.outcome.plan.newCount, 1u);
    EXPECT_TRUE(run.canAddCalled);
    EXPECT_TRUE(run.addCalled);
    ASSERT_EQ(run.added.size(), 1u);
    EXPECT_EQ(run.added.front().target, target);
    EXPECT_EQ(run.added.front().arguments, sample.arguments) << "launch arguments must reach the imported app";
    EXPECT_FALSE(Exists(sample.path)) << "the desktop shortcut moves to the Recycle Bin";
    EXPECT_FALSE(run.outcome.undoToken.empty());

    // What Launchpad stores keeps the arguments through the layout JSON.
    LaunchpadLayout layout;
    layout.customApps.push_back(LaunchpadCustomAppFromShortcut(run.added.front()));
    EXPECT_EQ(layout.customApps.front().path, target);
    EXPECT_EQ(layout.customApps.front().args, sample.arguments);
    LaunchpadLayout reloaded;
    ASSERT_TRUE(ParseLaunchpadLayoutJson(SerializeLaunchpadLayoutJson(layout), reloaded));
    ASSERT_EQ(reloaded.customApps.size(), 1u);
    EXPECT_EQ(reloaded.customApps.front().args, sample.arguments);

    ASSERT_TRUE(desktop_shortcut::UndoByToken(run.outcome.undoToken));
    EXPECT_TRUE(Exists(sample.path));
    desktop_shortcut::ShortcutInfo restored;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(sample.path, dirs, restored));
    EXPECT_EQ(restored.target, target);
    EXPECT_EQ(restored.arguments, sample.arguments);
    EXPECT_FALSE(desktop_shortcut::UndoByToken(run.outcome.undoToken)) << "an undo token is spent once";
}

TEST(LaunchpadShortcutDrop, DirectDropExistingTargetMergesButStillRecyclesAndAllowsUndo)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring target = temp.path + L"\\Game.exe";
    TouchFile(target);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    desktop_shortcut::ShortcutInfo sample = SampleShortcut(desktop + L"\\Test Game.lnk", target, temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(sample, sample.path));

    const DropRun run = RunDirectDrop({sample.path}, dirs, {desktop_shortcut::TargetKey(target)});
    ASSERT_TRUE(run.outcome.succeeded);
    EXPECT_EQ(run.outcome.plan.kind, desktop_shortcut::ShortcutDropKind::Merge);
    EXPECT_EQ(run.outcome.plan.newCount, 0u);
    EXPECT_FALSE(run.addCalled) << "an existing target is not added twice";
    EXPECT_FALSE(Exists(sample.path)) << "the duplicate shortcut still leaves the desktop";
    ASSERT_TRUE(desktop_shortcut::UndoByToken(run.outcome.undoToken));
    EXPECT_TRUE(Exists(sample.path));
}

TEST(LaunchpadShortcutDrop, DirectDropRejectsNonDesktopShortcut)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    const std::wstring sub = desktop + L"\\Sub";
    CreateDirectoryW(desktop.c_str(), nullptr);
    CreateDirectoryW(sub.c_str(), nullptr);
    TouchFile(temp.path + L"\\Game.exe");
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    const desktop_shortcut::ShortcutInfo sample = SampleShortcut(sub + L"\\Deep.lnk", temp.path + L"\\Game.exe", temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(sample, sample.path));

    const DropRun run = RunDirectDrop({sample.path}, dirs, {});
    EXPECT_FALSE(run.outcome.succeeded);
    EXPECT_EQ(run.outcome.rejection, desktop_shortcut::DropRejection::NotDesktop);
    EXPECT_EQ(run.outcome.rejectedPath, sample.path);
    EXPECT_FALSE(run.addCalled);
    EXPECT_TRUE(run.outcome.undoToken.empty());
    EXPECT_TRUE(Exists(sample.path)) << "a rejected shortcut is never deleted";
}

TEST(LaunchpadShortcutDrop, DirectDropRejectsRegularFileAndFolder)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring plain = desktop + L"\\notes.txt";
    const std::wstring folder = desktop + L"\\Folder.lnk";
    TouchFile(plain);
    CreateDirectoryW(folder.c_str(), nullptr);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};

    const DropRun plainRun = RunDirectDrop({plain}, dirs, {});
    EXPECT_FALSE(plainRun.outcome.succeeded);
    EXPECT_EQ(plainRun.outcome.rejection, desktop_shortcut::DropRejection::NotShortcut);
    EXPECT_FALSE(plainRun.addCalled);
    EXPECT_TRUE(Exists(plain));

    const DropRun folderRun = RunDirectDrop({folder}, dirs, {});
    EXPECT_FALSE(folderRun.outcome.succeeded);
    EXPECT_EQ(folderRun.outcome.rejection, desktop_shortcut::DropRejection::IsFolder);
    EXPECT_FALSE(folderRun.addCalled);
    const DWORD attrs = GetFileAttributesW(folder.c_str());
    EXPECT_NE(attrs, INVALID_FILE_ATTRIBUTES);
    EXPECT_NE(attrs & FILE_ATTRIBUTE_DIRECTORY, 0u) << "a folder named .lnk is never touched";
}

TEST(LaunchpadShortcutDrop, DirectDropRejectsBrokenTargetAndBatchDeduplicates)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring target = temp.path + L"\\Game.exe";
    TouchFile(target);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};

    const std::wstring brokenLnk = desktop + L"\\Broken.lnk";
    const desktop_shortcut::ShortcutInfo broken = SampleShortcut(brokenLnk, temp.path + L"\\gone.exe", temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(broken, brokenLnk));
    const DropRun brokenRun = RunDirectDrop({brokenLnk}, dirs, {});
    EXPECT_FALSE(brokenRun.outcome.succeeded);
    EXPECT_EQ(brokenRun.outcome.rejection, desktop_shortcut::DropRejection::InvalidTarget);
    EXPECT_TRUE(Exists(brokenLnk));

    const std::wstring first = desktop + L"\\First.lnk";
    const std::wstring second = desktop + L"\\Second.lnk";
    const desktop_shortcut::ShortcutInfo one = SampleShortcut(first, target, temp.path);
    const desktop_shortcut::ShortcutInfo two = SampleShortcut(second, target, temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(one, first));
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(two, second));
    const DropRun batch = RunDirectDrop({first, second}, dirs, {});
    ASSERT_TRUE(batch.outcome.succeeded);
    EXPECT_EQ(batch.outcome.plan.kind, desktop_shortcut::ShortcutDropKind::Add);
    EXPECT_EQ(batch.outcome.plan.newCount, 1u) << "the second shortcut targets the same executable";
    EXPECT_EQ(batch.added.size(), 1u);
    EXPECT_EQ(batch.outcome.moved.size(), 2u) << "both desktop shortcuts still move to the Recycle Bin";
    EXPECT_FALSE(Exists(first));
    EXPECT_FALSE(Exists(second));
    ASSERT_TRUE(desktop_shortcut::UndoByToken(batch.outcome.undoToken));
    EXPECT_TRUE(Exists(first));
    EXPECT_TRUE(Exists(second));
}

TEST(LaunchpadShortcutDrop, RecycleRefusesUnsafePaths)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    const std::wstring other = temp.path + L"\\Other";
    CreateDirectoryW(desktop.c_str(), nullptr);
    CreateDirectoryW(other.c_str(), nullptr);
    TouchFile(temp.path + L"\\App.exe");
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    const desktop_shortcut::ShortcutInfo outside = SampleShortcut(other + L"\\Outside.lnk", temp.path + L"\\App.exe", temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(outside, outside.path));

    desktop_shortcut::UndoRecord undo;
    desktop_shortcut::DropRejection why = desktop_shortcut::DropRejection::None;
    EXPECT_FALSE(desktop_shortcut::MoveShortcutToRecycleBin(outside, dirs, undo, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::NotDesktop);
    EXPECT_TRUE(Exists(outside.path)) << "a rejected path is never deleted";

    desktop_shortcut::ShortcutInfo stale = outside;
    stale.target = temp.path + L"\\different.exe";
    EXPECT_FALSE(desktop_shortcut::MoveShortcutToRecycleBin(stale, desktop_shortcut::DesktopDirs{other, L""}, undo, &why));
    EXPECT_TRUE(Exists(outside.path));
}

TEST(LaunchpadShortcutDrop, UndoRebuildsShortcutAndRunsFromNoticeAction)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    TouchFile(temp.path + L"\\App.exe");
    desktop_shortcut::ShortcutInfo info = SampleShortcut(desktop + L"\\Test Game.lnk", temp.path + L"\\App.exe", temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(info, info.path));
    desktop_shortcut::ShortcutInfo parsed;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(info.path, desktop_shortcut::DesktopDirs{desktop, L""}, parsed));
    ASSERT_TRUE(DeleteFileW(info.path.c_str())) << "simulate the shortcut having moved to the Recycle Bin";
    EXPECT_FALSE(Exists(info.path));

    desktop_shortcut::UndoRecord record;
    record.shortcut = parsed;
    const std::wstring token = desktop_shortcut::RememberUndo({record});
    ASSERT_FALSE(token.empty());
    Notice notice;
    notice.source = L"atrium";
    notice.action = L"launchpad-undo:" + token;
    EXPECT_TRUE(RunNoticeAction(NoticeActionEnv{}, notice));
    ASSERT_TRUE(Exists(parsed.path)) << "undo must bring the shortcut back";

    desktop_shortcut::ShortcutInfo rebuilt;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(parsed.path, desktop_shortcut::DesktopDirs{desktop, L""}, rebuilt));
    EXPECT_EQ(rebuilt.target, parsed.target);
    EXPECT_EQ(rebuilt.arguments, parsed.arguments);
    EXPECT_EQ(rebuilt.workingDirectory, parsed.workingDirectory);
    EXPECT_EQ(rebuilt.iconPath, parsed.iconPath);
    EXPECT_EQ(rebuilt.iconIndex, parsed.iconIndex);
    EXPECT_FALSE(desktop_shortcut::UndoByToken(token)) << "an undo token is spent once";
}

TEST(LaunchpadShortcutDrop, UndoKeepsExistingFileAndPicksAnotherName)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    TouchFile(temp.path + L"\\App.exe");
    desktop_shortcut::ShortcutInfo info = SampleShortcut(desktop + L"\\Test Game.lnk", temp.path + L"\\App.exe", temp.path);
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(info, info.path));
    desktop_shortcut::ShortcutInfo parsed;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(info.path, desktop_shortcut::DesktopDirs{desktop, L""}, parsed));

    std::wstring restored;
    ASSERT_TRUE(desktop_shortcut::RecreateShortcutFile(parsed, &restored));
    EXPECT_NE(restored, parsed.path);
    EXPECT_TRUE(Exists(restored));
    desktop_shortcut::ShortcutInfo again;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(restored, desktop_shortcut::DesktopDirs{desktop, L""}, again));
    EXPECT_EQ(again.target, parsed.target);
    EXPECT_EQ(again.arguments, parsed.arguments);
}

TEST(LaunchpadShortcutDrop, UrlDesktopRulesAndEncodings)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    const std::wstring sub = desktop + L"\\Sub";
    CreateDirectoryW(desktop.c_str(), nullptr);
    CreateDirectoryW(sub.c_str(), nullptr);
    const std::wstring iconFile = temp.path + L"\\game.ico";
    TouchFile(iconFile);
    TouchFile(desktop + L"\\notes.txt");
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};

    desktop_shortcut::ShortcutInfo parsed;
    desktop_shortcut::DropRejection why = desktop_shortcut::DropRejection::None;

    const std::wstring ansiUrl = desktop + L"\\Witcher.url";
    WriteBytes(ansiUrl, ToMultiByte(CP_ACP, UrlFileText(L"steam://rungameid/346110", iconFile, 5)));
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(ansiUrl, dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::None);
    EXPECT_EQ(parsed.target, L"steam://rungameid/346110");
    EXPECT_EQ(parsed.iconPath, iconFile);
    EXPECT_EQ(parsed.iconIndex, 5);
    EXPECT_EQ(parsed.fileName, L"Witcher.url");
    EXPECT_EQ(parsed.path, ansiUrl);
    EXPECT_FALSE(parsed.name.empty());

    const std::wstring unicodeUrl = L"https://example.com/游戏";
    const std::wstring utf8Path = desktop + L"\\Unicode.url";
    WriteBytes(utf8Path, ToMultiByte(CP_UTF8, UrlFileText(unicodeUrl, L"", 7)));
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(utf8Path, dirs, parsed, &why));
    EXPECT_EQ(parsed.target, unicodeUrl);
    EXPECT_TRUE(parsed.iconPath.size() >= 7 && _wcsicmp(parsed.iconPath.c_str() + parsed.iconPath.size() - 7, L"url.dll") == 0)
        << "a .url without IconFile falls back to the default internet shortcut icon";
    EXPECT_EQ(parsed.iconIndex, 0);

    const std::wstring utf8BomPath = desktop + L"\\Bom.url";
    {
        std::vector<uint8_t> bytes{0xEF, 0xBB, 0xBF};
        const std::vector<uint8_t> body = ToMultiByte(CP_UTF8, UrlFileText(L"https://example.com/页面", iconFile, 2));
        bytes.insert(bytes.end(), body.begin(), body.end());
        WriteBytes(utf8BomPath, bytes);
    }
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(utf8BomPath, dirs, parsed, &why));
    EXPECT_EQ(parsed.target, L"https://example.com/页面");
    EXPECT_EQ(parsed.iconIndex, 2);

    const std::wstring utf16Path = desktop + L"\\Wide.url";
    WriteBytes(utf16Path, ToUtf16Le(UrlFileText(L"steam://rungameid/292030", iconFile, -3), true));
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(utf16Path, dirs, parsed, &why));
    EXPECT_EQ(parsed.target, L"steam://rungameid/292030");
    EXPECT_EQ(parsed.iconIndex, -3);
    const std::wstring upperPath = desktop + L"\\Upper.URL";
    ASSERT_TRUE(desktop_shortcut::CreateUrlShortcutFile(parsed, upperPath));
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(upperPath, dirs, parsed, &why));
    EXPECT_EQ(parsed.target, L"steam://rungameid/292030");
    EXPECT_EQ(parsed.iconPath, iconFile);
    EXPECT_EQ(parsed.iconIndex, -3);

    const std::wstring emptyPath = desktop + L"\\Empty.url";
    WriteBytes(emptyPath, ToUtf16Le(L"[InternetShortcut]\r\nURL=\r\n", true));
    EXPECT_FALSE(desktop_shortcut::ReadDesktopShortcut(emptyPath, dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::InvalidTarget);
    const std::wstring noSectionPath = desktop + L"\\NoSection.url";
    WriteBytes(noSectionPath, ToMultiByte(CP_ACP, L"[Other]\r\nURL=steam://rungameid/1\r\n"));
    EXPECT_FALSE(desktop_shortcut::ReadDesktopShortcut(noSectionPath, dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::InvalidTarget);
    const std::wstring badSchemePath = desktop + L"\\BadScheme.url";
    WriteBytes(badSchemePath, ToMultiByte(CP_ACP, UrlFileText(L"C:\\Windows\\notepad.exe", L"", 0)));
    EXPECT_FALSE(desktop_shortcut::ReadDesktopShortcut(badSchemePath, dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::InvalidTarget);

    const std::wstring subPath = sub + L"\\Deep.url";
    desktop_shortcut::ShortcutInfo deep;
    deep.path = subPath;
    deep.fileName = L"Deep.url";
    deep.name = L"Deep";
    deep.target = L"steam://rungameid/292030";
    ASSERT_TRUE(desktop_shortcut::CreateUrlShortcutFile(deep, subPath));
    EXPECT_FALSE(desktop_shortcut::ReadDesktopShortcut(subPath, dirs, parsed, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::NotDesktop);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(desktop + L"\\notes.txt", dirs), desktop_shortcut::DropRejection::NotShortcut);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(desktop + L"\\Missing.url", dirs), desktop_shortcut::DropRejection::Missing);
    CreateDirectoryW((desktop + L"\\Folder.url").c_str(), nullptr);
    EXPECT_EQ(desktop_shortcut::CheckDroppedShortcutPath(desktop + L"\\Folder.url", dirs), desktop_shortcut::DropRejection::IsFolder);

    EXPECT_FALSE(desktop_shortcut::HasUrlExtension(L".url"));
    EXPECT_TRUE(desktop_shortcut::HasUrlExtension(L"a.URL"));
    EXPECT_FALSE(desktop_shortcut::HasUrlExtension(L"a.url.txt"));
    EXPECT_TRUE(desktop_shortcut::HasUrlExtension(L"dir\\a.url"));
    EXPECT_TRUE(desktop_shortcut::IsUrlTarget(L"steam://rungameid/1"));
    EXPECT_FALSE(desktop_shortcut::IsUrlTarget(L"C:\\Windows\\notepad.exe"));
    EXPECT_FALSE(desktop_shortcut::IsUrlTarget(L"\\\\server\\share"));
}

TEST(LaunchpadShortcutDrop, UrlTargetKeyNormalization)
{
    EXPECT_EQ(desktop_shortcut::TargetKey(L"STEAM://RUNGAMEID/346110"), desktop_shortcut::TargetKey(L"steam://rungameid/346110"));
    EXPECT_EQ(desktop_shortcut::TargetKey(L"HTTPS://Example.COM/Path/Case?Q=A#Frag"), desktop_shortcut::TargetKey(L"https://example.com/Path/Case?Q=A#Frag"));
    EXPECT_NE(desktop_shortcut::TargetKey(L"https://example.com/Path"), desktop_shortcut::TargetKey(L"https://example.com/path"));
    EXPECT_EQ(desktop_shortcut::TargetKey(L"https://example.com/A/B"), desktop_shortcut::TargetKey(L"https://example.com/A/B"));
    EXPECT_NE(desktop_shortcut::TargetKey(L"steam://rungameid/1"), desktop_shortcut::TargetKey(L"steam://rungameid/2")) << "different URLs stay distinct";
    EXPECT_NE(desktop_shortcut::TargetKey(L"steam://rungameid/1"), desktop_shortcut::TargetKey(L"C:\\Games\\Game.exe"));
}

TEST(LaunchpadShortcutDrop, UrlDropAddsDeduplicatesAndUndoes)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring iconFile = temp.path + L"\\game.ico";
    TouchFile(iconFile);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    const std::wstring url = L"steam://rungameid/346110";
    desktop_shortcut::ShortcutInfo info;
    info.path = desktop + L"\\ARK.url";
    info.fileName = L"ARK.url";
    info.name = L"ARK";
    info.target = url;
    info.iconPath = iconFile;
    info.iconIndex = 4;
    ASSERT_TRUE(desktop_shortcut::CreateUrlShortcutFile(info, info.path));

    const DropRun run = RunDirectDrop({info.path}, dirs, {});
    ASSERT_TRUE(run.outcome.succeeded);
    EXPECT_EQ(run.outcome.plan.kind, desktop_shortcut::ShortcutDropKind::Add);
    EXPECT_EQ(run.outcome.plan.newCount, 1u);
    EXPECT_TRUE(run.canAddCalled);
    EXPECT_TRUE(run.addCalled);
    ASSERT_EQ(run.added.size(), 1u);
    EXPECT_EQ(run.added.front().target, url);
    EXPECT_EQ(run.added.front().iconPath, iconFile);
    EXPECT_EQ(run.added.front().iconIndex, 4);
    EXPECT_FALSE(Exists(info.path)) << "the desktop .url moves to the Recycle Bin";
    EXPECT_FALSE(run.outcome.undoToken.empty());

    LaunchpadLayout layout;
    layout.customApps.push_back(LaunchpadCustomAppFromShortcut(run.added.front()));
    EXPECT_EQ(layout.customApps.front().path, url) << "the imported app is keyed by its URL";
    EXPECT_EQ(layout.customApps.front().target, url);
    EXPECT_EQ(layout.customApps.front().iconPath, iconFile);
    EXPECT_EQ(layout.customApps.front().iconIndex, 4);
    LaunchpadLayout reloaded;
    ASSERT_TRUE(ParseLaunchpadLayoutJson(SerializeLaunchpadLayoutJson(layout), reloaded));
    ASSERT_EQ(reloaded.customApps.size(), 1u);
    EXPECT_EQ(reloaded.customApps.front().iconPath, iconFile);
    EXPECT_EQ(reloaded.customApps.front().iconIndex, 4);

    ASSERT_TRUE(desktop_shortcut::UndoByToken(run.outcome.undoToken));
    EXPECT_TRUE(Exists(info.path));
    desktop_shortcut::ShortcutInfo restored;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(info.path, dirs, restored));
    EXPECT_EQ(restored.target, url);
    EXPECT_EQ(restored.iconPath, iconFile);
    EXPECT_EQ(restored.iconIndex, 4);

    desktop_shortcut::ShortcutInfo second = info;
    second.path = desktop + L"\\ARK Copy.url";
    second.fileName = L"ARK Copy.url";
    second.target = L"STEAM://RUNGAMEID/346110";
    ASSERT_TRUE(desktop_shortcut::CreateUrlShortcutFile(second, second.path));
    const DropRun merge = RunDirectDrop({second.path}, dirs, {desktop_shortcut::TargetKey(url)});
    ASSERT_TRUE(merge.outcome.succeeded);
    EXPECT_EQ(merge.outcome.plan.kind, desktop_shortcut::ShortcutDropKind::Merge);
    EXPECT_EQ(merge.outcome.plan.newCount, 0u);
    EXPECT_FALSE(merge.addCalled) << "the same URL in another case is already in Launchpad";
    EXPECT_FALSE(Exists(second.path)) << "the duplicate .url still leaves the desktop";
    ASSERT_TRUE(desktop_shortcut::UndoByToken(merge.outcome.undoToken));
    EXPECT_TRUE(Exists(second.path));

    desktop_shortcut::ShortcutInfo first = info;
    first.path = desktop + L"\\Batch A.url";
    desktop_shortcut::ShortcutInfo other = info;
    other.path = desktop + L"\\Batch B.url";
    other.target = L"STEAM://RUNGAMEID/346110";
    ASSERT_TRUE(desktop_shortcut::CreateUrlShortcutFile(first, first.path));
    ASSERT_TRUE(desktop_shortcut::CreateUrlShortcutFile(other, other.path));
    const DropRun batch = RunDirectDrop({first.path, other.path}, dirs, {});
    ASSERT_TRUE(batch.outcome.succeeded);
    EXPECT_EQ(batch.outcome.plan.kind, desktop_shortcut::ShortcutDropKind::Add);
    EXPECT_EQ(batch.outcome.plan.newCount, 1u) << "the second .url has the same URL";
    EXPECT_EQ(batch.outcome.moved.size(), 2u) << "both .url files still move to the Recycle Bin";
    EXPECT_FALSE(Exists(first.path));
    EXPECT_FALSE(Exists(other.path));
    ASSERT_TRUE(desktop_shortcut::UndoByToken(batch.outcome.undoToken));
    EXPECT_TRUE(Exists(first.path));
    EXPECT_TRUE(Exists(other.path));

    desktop_shortcut::ShortcutInfo stale = info;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(info.path, dirs, stale));
    stale.target = L"steam://rungameid/999999";
    desktop_shortcut::UndoRecord undo;
    desktop_shortcut::DropRejection why = desktop_shortcut::DropRejection::None;
    EXPECT_FALSE(desktop_shortcut::MoveShortcutToRecycleBin(stale, dirs, undo, &why));
    EXPECT_EQ(why, desktop_shortcut::DropRejection::InvalidTarget);
    EXPECT_TRUE(Exists(info.path)) << "a .url whose URL changed since the plan is never deleted";

    std::wstring rebuiltPath;
    desktop_shortcut::ShortcutInfo parsed;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(info.path, dirs, parsed));
    ASSERT_TRUE(desktop_shortcut::RecreateShortcutFile(parsed, &rebuiltPath));
    EXPECT_NE(rebuiltPath, parsed.path);
    EXPECT_TRUE(rebuiltPath.ends_with(L".url"));
    EXPECT_TRUE(Exists(rebuiltPath));
    desktop_shortcut::ShortcutInfo rebuilt;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(rebuiltPath, dirs, rebuilt));
    EXPECT_EQ(rebuilt.target, url);
    EXPECT_EQ(rebuilt.iconPath, iconFile);
    EXPECT_EQ(rebuilt.iconIndex, 4);
    ASSERT_TRUE(DeleteFileW(rebuiltPath.c_str()));
    ASSERT_TRUE(DeleteFileW(info.path.c_str())) << "simulate the .url having moved to the Recycle Bin";
    desktop_shortcut::UndoRecord record;
    record.shortcut = parsed;
    const std::wstring token = desktop_shortcut::RememberUndo({record});
    ASSERT_TRUE(desktop_shortcut::UndoByToken(token));
    ASSERT_TRUE(Exists(parsed.path)) << "undo recreates a missing .url from its URL and icon";
    desktop_shortcut::ShortcutInfo afterUndo;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(parsed.path, dirs, afterUndo));
    EXPECT_EQ(afterUndo.target, url);
    EXPECT_EQ(afterUndo.iconIndex, 4);
}

TEST(LaunchpadShortcutDrop, ProtocolUrlLaunchesAsUri)
{
    CatalogApp urlApp{L"ARK", L"steam://rungameid/346110", {}, L"steam://rungameid/346110"};
    const LaunchRequest request = CatalogLaunchRequest(urlApp);
    EXPECT_EQ(request.kind, LaunchTargetKind::Uri);
    EXPECT_EQ(request.target, L"steam://rungameid/346110");
    EXPECT_TRUE(request.parameters.empty());
    EXPECT_TRUE(request.workingDirectory.empty());
    EXPECT_FALSE(request.preferExplorerShell) << "protocol URLs go through ShellExecute, not Explorer COM";
    const CatalogApp imported =
        BuildCachedCustomCatalogApp(L"steam://rungameid/346110", L"ARK", L"steam://rungameid/346110", {}, {}, {}, L"C:\\Windows\\System32\\url.dll", 0);
    EXPECT_EQ(CatalogLaunchRequest(imported).kind, LaunchTargetKind::Uri);
    EXPECT_EQ(CatalogLaunchRequest(imported).target, L"steam://rungameid/346110");
}

TEST(LaunchpadShortcutDrop, BulkImportSkipsBadShortcutsAndLeavesOtherFiles)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    const std::wstring publicDesktop = temp.path + L"\\PublicDesktop";
    const std::wstring sub = desktop + L"\\Sub";
    CreateDirectoryW(desktop.c_str(), nullptr);
    CreateDirectoryW(publicDesktop.c_str(), nullptr);
    CreateDirectoryW(sub.c_str(), nullptr);
    const std::wstring gameTarget = temp.path + L"\\Game.exe";
    const std::wstring appTarget = temp.path + L"\\App.exe";
    const std::wstring sharedTarget = temp.path + L"\\Shared.exe";
    TouchFile(gameTarget);
    TouchFile(appTarget);
    TouchFile(sharedTarget);
    const desktop_shortcut::DesktopDirs dirs{desktop, publicDesktop};

    const auto lnk = [&](const std::wstring& path, const std::wstring& target) {
        const desktop_shortcut::ShortcutInfo info = SampleShortcut(path, target, temp.path);
        return desktop_shortcut::CreateShortcutFile(info, path);
    };
    const std::wstring aGame = desktop + L"\\A Game.lnk";
    const std::wstring bCopy = desktop + L"\\B Copy.lnk";
    const std::wstring cApp = desktop + L"\\C App.lnk";
    const std::wstring shared = publicDesktop + L"\\Shared Game.lnk";
    ASSERT_TRUE(lnk(aGame, gameTarget));
    ASSERT_TRUE(lnk(bCopy, gameTarget));
    ASSERT_TRUE(lnk(cApp, appTarget));
    ASSERT_TRUE(lnk(shared, sharedTarget));
    const std::wstring broken = desktop + L"\\Broken.lnk";
    ASSERT_TRUE(lnk(broken, temp.path + L"\\gone.exe"));
    ASSERT_TRUE(lnk(sub + L"\\Deep.lnk", gameTarget));

    const auto url = [&](const std::wstring& path, const std::wstring& target) {
        desktop_shortcut::ShortcutInfo info;
        info.path = path;
        info.fileName = path.substr(path.find_last_of(L'\\') + 1);
        info.name = info.fileName;
        info.target = target;
        return desktop_shortcut::CreateUrlShortcutFile(info, path);
    };
    const std::wstring oneUrl = desktop + L"\\Link.url";
    const std::wstring twoUrl = publicDesktop + L"\\Shared.url";
    const std::wstring badUrl = desktop + L"\\Bad.url";
    ASSERT_TRUE(url(oneUrl, L"https://example.com/One"));
    ASSERT_TRUE(url(twoUrl, L"https://example.com/Two"));
    WriteBytes(badUrl, ToMultiByte(CP_ACP, UrlFileText(L"C:\\Windows\\notepad.exe", L"", 0)));

    const std::wstring notes = desktop + L"\\Notes.txt";
    const std::wstring report = desktop + L"\\Report.pdf";
    const std::wstring tool = desktop + L"\\Tool.exe";
    const std::wstring folderLnk = desktop + L"\\Folder.lnk";
    const std::wstring folderUrl = desktop + L"\\Folder.url";
    TouchFile(notes);
    TouchFile(report);
    TouchFile(tool);
    CreateDirectoryW(folderLnk.c_str(), nullptr);
    CreateDirectoryW(folderUrl.c_str(), nullptr);

    const std::vector<std::wstring> listed = desktop_shortcut::ListDesktopShortcutFiles(dirs);
    EXPECT_EQ(listed.size(), 8u) << "only direct .lnk/.url files of both desktops are candidates";
    EXPECT_EQ(std::ranges::find(listed, sub + L"\\Deep.lnk"), listed.end());
    EXPECT_EQ(std::ranges::find(listed, notes), listed.end());
    EXPECT_EQ(std::ranges::find(listed, folderLnk), listed.end());

    const std::wstring appKey = desktop_shortcut::TargetKey(appTarget);
    std::vector<desktop_shortcut::ShortcutInfo> added;
    bool addCalled = false;
    const desktop_shortcut::ShortcutImportOutcome outcome = desktop_shortcut::RunDesktopShortcutImport(
        dirs, [&](const std::wstring& key) { return key == appKey; }, [](size_t) { return true; },
        [&](const std::vector<desktop_shortcut::ShortcutInfo>& shortcuts) {
            addCalled = true;
            added = shortcuts;
            return true;
        });
    EXPECT_EQ(outcome.scanned, 8u);
    EXPECT_EQ(outcome.added, 4u) << "A Game, Link.url, Shared Game and Shared.url are new";
    EXPECT_EQ(outcome.existing, 2u) << "B Copy repeats Game and C App was already in Launchpad";
    EXPECT_EQ(outcome.skipped, 2u) << "Broken.lnk and Bad.url are skipped one by one";
    ASSERT_EQ(outcome.moved.size(), 6u);
    EXPECT_TRUE(addCalled);
    ASSERT_EQ(added.size(), 4u);
    for (const std::wstring& path : {aGame, bCopy, cApp, shared, oneUrl, twoUrl})
        EXPECT_FALSE(Exists(path)) << "every valid shortcut leaves the desktop";
    for (const std::wstring& path : {broken, badUrl, notes, report, tool, folderLnk, folderUrl, sub + L"\\Deep.lnk"})
        EXPECT_TRUE(Exists(path)) << "invalid shortcuts and non-shortcut files are never touched";
    EXPECT_NE(GetFileAttributesW(folderLnk.c_str()) & FILE_ATTRIBUTE_DIRECTORY, 0u);

    ASSERT_FALSE(outcome.undoToken.empty());
    ASSERT_TRUE(desktop_shortcut::UndoByToken(outcome.undoToken)) << "undo restores new and existing moves alike";
    for (const std::wstring& path : {aGame, bCopy, cApp, shared, oneUrl, twoUrl}) {
        desktop_shortcut::ShortcutInfo restored;
        EXPECT_TRUE(desktop_shortcut::ReadDesktopShortcut(path, dirs, restored)) << "restored shortcut must parse again";
    }
    EXPECT_FALSE(desktop_shortcut::UndoByToken(outcome.undoToken));
}

TEST(LaunchpadShortcutDrop, BulkImportHandlesMoreThanDropLimit)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    constexpr int kCount = 34; // beyond the 32-shortcut drag-drop cap
    std::vector<std::wstring> paths;
    for (int i = 0; i < kCount; ++i) {
        const std::wstring target = temp.path + L"\\Target" + std::to_wstring(i) + L".exe";
        TouchFile(target);
        const std::wstring path = desktop + L"\\Bulk " + std::to_wstring(i) + L".lnk";
        ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(SampleShortcut(path, target, temp.path), path));
        paths.push_back(path);
    }
    size_t addedCount = 0;
    const desktop_shortcut::ShortcutImportOutcome outcome = desktop_shortcut::RunDesktopShortcutImport(
        dirs, [](const std::wstring&) { return false; }, [](size_t) { return true; },
        [&](const std::vector<desktop_shortcut::ShortcutInfo>& shortcuts) {
            addedCount = shortcuts.size();
            return true;
        });
    EXPECT_EQ(outcome.scanned, size_t(kCount));
    EXPECT_EQ(outcome.added, size_t(kCount)) << "the whole desktop is imported, never truncated at 32";
    EXPECT_EQ(outcome.existing, 0u);
    EXPECT_EQ(outcome.skipped, 0u);
    EXPECT_EQ(addedCount, size_t(kCount));
    for (const std::wstring& path : paths)
        EXPECT_FALSE(Exists(path));
    ASSERT_TRUE(desktop_shortcut::UndoByToken(outcome.undoToken));
    for (const std::wstring& path : paths)
        EXPECT_TRUE(Exists(path));
}

TEST(LaunchpadShortcutDrop, BulkImportSkipsOverCapacityWithoutStopping)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring gameA = temp.path + L"\\GameA.exe";
    const std::wstring gameB = temp.path + L"\\GameB.exe";
    const std::wstring app = temp.path + L"\\App.exe";
    TouchFile(gameA);
    TouchFile(gameB);
    TouchFile(app);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    const std::wstring first = desktop + L"\\New1.lnk";
    const std::wstring second = desktop + L"\\New2.lnk";
    const std::wstring existing = desktop + L"\\Existing.lnk";
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(SampleShortcut(first, gameA, temp.path), first));
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(SampleShortcut(second, gameB, temp.path), second));
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(SampleShortcut(existing, app, temp.path), existing));

    const std::wstring appKey = desktop_shortcut::TargetKey(app);
    size_t addedCount = 0;
    const desktop_shortcut::ShortcutImportOutcome outcome = desktop_shortcut::RunDesktopShortcutImport(
        dirs, [&](const std::wstring& key) { return key == appKey; }, [](size_t newCount) { return newCount <= 1; },
        [&](const std::vector<desktop_shortcut::ShortcutInfo>& shortcuts) {
            addedCount = shortcuts.size();
            return true;
        });
    EXPECT_EQ(outcome.scanned, 3u);
    EXPECT_EQ(outcome.added, 1u) << "only one new tile fits";
    EXPECT_EQ(outcome.existing, 1u) << "an already present target still moves, capacity or not";
    EXPECT_EQ(outcome.skipped, 1u) << "the second new shortcut stays on the desktop";
    EXPECT_EQ(addedCount, 1u);
    EXPECT_FALSE(Exists(first));
    EXPECT_FALSE(Exists(existing));
    EXPECT_TRUE(Exists(second));
    ASSERT_TRUE(desktop_shortcut::UndoByToken(outcome.undoToken));
    EXPECT_TRUE(Exists(first));
    EXPECT_TRUE(Exists(existing));
    EXPECT_TRUE(Exists(second));
}

TEST(LaunchpadShortcutDrop, BulkImportAddFailureRestoresEverything)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring game = temp.path + L"\\Game.exe";
    const std::wstring app = temp.path + L"\\App.exe";
    TouchFile(game);
    TouchFile(app);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    const std::wstring fresh = desktop + L"\\New.lnk";
    const std::wstring existing = desktop + L"\\Existing.lnk";
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(SampleShortcut(fresh, game, temp.path), fresh));
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(SampleShortcut(existing, app, temp.path), existing));
    const std::wstring appKey = desktop_shortcut::TargetKey(app);
    const desktop_shortcut::ShortcutImportOutcome outcome = desktop_shortcut::RunDesktopShortcutImport(
        dirs, [&](const std::wstring& key) { return key == appKey; }, [](size_t) { return true; },
        [](const std::vector<desktop_shortcut::ShortcutInfo>&) { return false; });
    EXPECT_EQ(outcome.added, 0u);
    EXPECT_EQ(outcome.existing, 0u);
    EXPECT_EQ(outcome.skipped, 2u);
    EXPECT_TRUE(outcome.moved.empty());
    EXPECT_TRUE(outcome.undoToken.empty());
    EXPECT_TRUE(Exists(fresh)) << "a refused add rolls every move back";
    EXPECT_TRUE(Exists(existing));
}

TEST(LaunchpadShortcutDrop, BulkImportNoticeText)
{
    const NoticeText full = FormatLaunchpadImportNotice(5, 2, 1, true);
    EXPECT_EQ(full.title, L"Moved 7 shortcuts");
    EXPECT_EQ(full.body, L"Added 5 \u00B7 Existing 2 \u00B7 Skipped 1 \u00B7 Revert");
    EXPECT_EQ(full.body.find(L"Recycle Bin"), std::wstring::npos) << "the two-line body keeps room for the undo hint";

    const NoticeText one = FormatLaunchpadImportNotice(1, 0, 0, true);
    EXPECT_EQ(one.title, L"Moved 1 shortcut");
    EXPECT_EQ(one.body, L"Added 1 \u00B7 Existing 0 \u00B7 Skipped 0 \u00B7 Revert");

    const NoticeText none = FormatLaunchpadImportNotice(0, 0, 2, false);
    EXPECT_EQ(none.title, L"No shortcuts moved");
    EXPECT_EQ(none.body, L"Added 0 \u00B7 Existing 0 \u00B7 Skipped 2");
    EXPECT_EQ(none.body.find(L"Revert"), std::wstring::npos) << "no undo hint when nothing can be restored";

    const NoticeText empty = FormatLaunchpadImportNotice(0, 0, 0, false);
    EXPECT_EQ(empty.title, L"No shortcuts found");
    EXPECT_NE(empty.body.find(L".lnk"), std::wstring::npos);

    // The widest body the card's two lines must hold: two-digit counts, the hidden icons with the
    // already-hidden count, and the undo hint.
    const NoticeText widest = FormatLaunchpadImportNotice(12, 12, 12, true, 12, 12);
    EXPECT_EQ(widest.body, L"Added 12 \u00B7 Existing 12 \u00B7 Skipped 12 \u00B7 System icons: 12 new (12 already hidden) \u00B7 Revert");
    EXPECT_LE(widest.body.size(), 90u) << "the card shows two lines of body; longer text hides the undo hint";
}

TEST(LaunchpadShortcutDrop, UndoManifestRoundTripRestoresThroughHelper)
{
    const TempDir temp;
    const std::wstring desktop = temp.path + L"\\Desktop";
    CreateDirectoryW(desktop.c_str(), nullptr);
    const std::wstring target = temp.path + L"\\Game.exe";
    TouchFile(target);
    const desktop_shortcut::DesktopDirs dirs{desktop, L""};
    const std::wstring path = desktop + L"\\Game.lnk";
    ASSERT_TRUE(desktop_shortcut::CreateShortcutFile(SampleShortcut(path, target, temp.path), path));
    desktop_shortcut::ShortcutInfo parsed;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(path, dirs, parsed));
    desktop_shortcut::UndoRecord record;
    desktop_shortcut::DropRejection why = desktop_shortcut::DropRejection::None;
    ASSERT_TRUE(desktop_shortcut::MoveShortcutToRecycleBin(parsed, dirs, record, &why));
    EXPECT_FALSE(Exists(path));

    const std::wstring manifest = temp.path + L"\\undo.bin";
    ASSERT_TRUE(desktop_shortcut::SaveUndoManifest(manifest, {record}));
    ASSERT_EQ(desktop_shortcut::RunUndoHelper(manifest), 0) << "the elevated helper restores a manifest as written";
    EXPECT_TRUE(Exists(path));
    desktop_shortcut::ShortcutInfo restored;
    ASSERT_TRUE(desktop_shortcut::ReadDesktopShortcut(path, dirs, restored));
    EXPECT_EQ(restored.target, target);
    EXPECT_EQ(restored.arguments, parsed.arguments);
    EXPECT_EQ(desktop_shortcut::RunUndoHelper(temp.path + L"\\missing.bin"), 2);
}

} // namespace atrium

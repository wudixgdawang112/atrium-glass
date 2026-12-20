#include "shell/desktop_shortcut.h"

#include "log.h"
#include "shell/drop_target.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <knownfolders.h>
#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>
#include <winrt/base.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cwctype>
#include <map>
#include <set>

namespace atrium::desktop_shortcut {

namespace {

constexpr size_t kMaxPathBuffer = 32768;
constexpr size_t kMaxUndoBatches = 32;

std::wstring FoldLower(std::wstring value)
{
    for (wchar_t& ch : value)
        ch = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch)));
    return value;
}

std::wstring_view FileNameOf(std::wstring_view path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring_view::npos ? path : path.substr(slash + 1);
}

bool IsDriveOrUnc(std::wstring_view path)
{
    if (path.size() >= 3 && std::iswalpha(static_cast<wint_t>(path[0])) != 0 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/'))
        return true;
    return path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\';
}

std::wstring TrimWhitespace(std::wstring value)
{
    size_t first = 0;
    while (first < value.size() && std::iswspace(static_cast<wint_t>(value[first])) != 0)
        ++first;
    size_t last = value.size();
    while (last > first && std::iswspace(static_cast<wint_t>(value[last - 1])) != 0)
        --last;
    return value.substr(first, last - first);
}

std::wstring FullPathOf(std::wstring_view path)
{
    if (path.empty() || !IsDriveOrUnc(path))
        return std::wstring(path);
    const std::wstring input(path);
    const DWORD needed = GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
    if (needed == 0)
        return input;
    std::wstring out(needed, L'\0');
    const DWORD copied = GetFullPathNameW(input.c_str(), needed, out.data(), nullptr);
    if (copied == 0 || copied >= needed)
        return input;
    out.resize(copied);
    return out;
}

std::wstring LongPathOf(const std::wstring& path)
{
    if (path.empty())
        return path;
    const DWORD needed = GetLongPathNameW(path.c_str(), nullptr, 0);
    if (needed == 0)
        return path;
    std::wstring out(needed, L'\0');
    const DWORD copied = GetLongPathNameW(path.c_str(), out.data(), needed);
    if (copied == 0 || copied >= needed)
        return path;
    out.resize(copied);
    return out;
}

// Compares folders: full path, forward slashes unified, trailing separator dropped, case folded.
std::wstring FolderCompareKey(std::wstring_view folder)
{
    std::wstring key = FullPathOf(folder);
    std::replace(key.begin(), key.end(), L'/', L'\\');
    while (key.size() > 3 && key.back() == L'\\')
        key.pop_back();
    return FoldLower(std::move(key));
}

bool FileIsRegularFile(const std::wstring& path)
{
    if (path.empty())
        return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool FileExists(const std::wstring& path)
{
    if (path.empty())
        return false;
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring ShortcutDisplayName(const std::wstring& path, const std::wstring& fallback)
{
    winrt::com_ptr<IShellItem> item;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(item.put()))) && item) {
        PWSTR text = nullptr;
        std::wstring out;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &text)) && text && *text)
            out = text;
        if (text)
            CoTaskMemFree(text);
        if (!out.empty())
            return out;
    }
    return fallback;
}

std::wstring StemOf(std::wstring_view fileName)
{
    const size_t dot = fileName.rfind(L'.');
    return dot == std::wstring_view::npos ? std::wstring(fileName) : std::wstring(fileName.substr(0, dot));
}

// Scheme length including ':', or 0 when `target` does not start with a URI scheme. A single letter
// before ':' is a drive, not a scheme.
size_t UrlSchemeLength(std::wstring_view target)
{
    if (target.size() < 3 || std::iswalpha(static_cast<wint_t>(target[0])) == 0)
        return 0;
    size_t i = 1;
    while (i < target.size()) {
        const wchar_t ch = target[i];
        if (std::iswalnum(static_cast<wint_t>(ch)) != 0 || ch == L'+' || ch == L'-' || ch == L'.')
            ++i;
        else
            break;
    }
    if (i < 2 || i >= target.size() || target[i] != L':')
        return 0;
    return i + 1;
}

std::wstring DefaultUrlIconPath()
{
    const std::wstring expanded = ExpandEnvironment(L"%SystemRoot%\\System32\\url.dll");
    return FileExists(expanded) ? expanded : std::wstring{};
}

bool ReadAllBytes(const std::wstring& path, std::vector<uint8_t>& out)
{
    out.clear();
    const HANDLE file =
        CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 || size.QuadPart > (1 << 20)) {
        CloseHandle(file);
        return false;
    }
    out.resize(size_t(size.QuadPart));
    size_t total = 0;
    while (total < out.size()) {
        DWORD read = 0;
        const DWORD chunk = DWORD((std::min)(out.size() - total, size_t(1 << 16)));
        if (!ReadFile(file, out.data() + total, chunk, &read, nullptr) || read == 0) {
            CloseHandle(file);
            out.clear();
            return false;
        }
        total += read;
    }
    CloseHandle(file);
    return true;
}

// .url files may be ANSI, UTF-8 or UTF-16; decode from the byte order mark, a NUL-byte pattern, then
// strict UTF-8, falling back to the system ANSI code page for legacy files.
std::wstring DecodeUrlText(const std::vector<uint8_t>& bytes)
{
    const auto decodeUtf16 = [&](size_t offset, bool bigEndian) {
        std::wstring out;
        out.reserve((bytes.size() - offset) / 2);
        for (size_t i = offset; i + 1 < bytes.size(); i += 2) {
            const wchar_t lo = bigEndian ? bytes[i + 1] : bytes[i];
            const wchar_t hi = bigEndian ? bytes[i] : bytes[i + 1];
            out.push_back(static_cast<wchar_t>(lo | (hi << 8)));
        }
        return out;
    };
    if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
        return decodeUtf16(2, false);
    if (bytes.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF)
        return decodeUtf16(2, true);
    size_t offset = 0;
    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        offset = 3;
    if (offset == 0 && bytes.size() >= 4) {
        size_t zerosOdd = 0, zerosEven = 0;
        const size_t sample = (std::min)(bytes.size(), size_t(64));
        for (size_t i = 0; i < sample; ++i) {
            if (bytes[i] != 0)
                continue;
            if ((i & 1) != 0)
                ++zerosOdd;
            else
                ++zerosEven;
        }
        if (zerosOdd > sample / 4 && zerosOdd > zerosEven * 2)
            return decodeUtf16(0, false);
        if (zerosEven > sample / 4 && zerosEven > zerosOdd * 2)
            return decodeUtf16(0, true);
    }
    const char* raw = reinterpret_cast<const char*>(bytes.data() + offset);
    const int length = int(bytes.size() - offset);
    if (length > 0) {
        const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw, length, nullptr, 0);
        if (needed > 0) {
            std::wstring out(size_t(needed), L'\0');
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw, length, out.data(), needed);
            return out;
        }
        const int ansiNeeded = MultiByteToWideChar(CP_ACP, 0, raw, length, nullptr, 0);
        if (ansiNeeded > 0) {
            std::wstring out(size_t(ansiNeeded), L'\0');
            MultiByteToWideChar(CP_ACP, 0, raw, length, out.data(), ansiNeeded);
            return out;
        }
    }
    return {};
}

bool ParseUrlShortcutFile(const std::wstring& path, ShortcutInfo& out, DropRejection* why)
{
    out = {};
    const auto fail = [&](DropRejection reason) {
        if (why)
            *why = reason;
        return false;
    };
    std::vector<uint8_t> bytes;
    if (!ReadAllBytes(path, bytes))
        return fail(DropRejection::Unreadable);
    std::wstring text = DecodeUrlText(bytes);
    if (const size_t nul = text.find(L'\0'); nul != std::wstring::npos)
        text.resize(nul);

    std::wstring url, iconFile;
    int iconIndex = 0;
    bool inSection = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find_first_of(L"\r\n", pos);
        if (end == std::wstring::npos)
            end = text.size();
        const std::wstring line = TrimWhitespace(text.substr(pos, end - pos));
        pos = end;
        while (pos < text.size() && (text[pos] == L'\r' || text[pos] == L'\n'))
            ++pos;
        if (line.empty() || line[0] == L';' || line[0] == L'#')
            continue;
        if (line.front() == L'[') {
            const size_t close = line.find(L']');
            if (close != std::wstring::npos)
                inSection = FoldLower(TrimWhitespace(line.substr(1, close - 1))) == L"internetshortcut";
            continue;
        }
        if (!inSection)
            continue;
        const size_t eq = line.find(L'=');
        if (eq == std::wstring::npos)
            continue;
        const std::wstring key = FoldLower(TrimWhitespace(line.substr(0, eq)));
        const std::wstring value = TrimWhitespace(line.substr(eq + 1));
        if (key == L"url") {
            url = value;
        } else if (key == L"iconfile") {
            iconFile = value;
        } else if (key == L"iconindex") {
            wchar_t* stop = nullptr;
            const long parsed = std::wcstol(value.c_str(), &stop, 10);
            if (stop && stop != value.c_str())
                iconIndex = int(parsed);
        }
    }
    if (url.empty() || !IsUrlTarget(url))
        return fail(DropRejection::InvalidTarget);

    out.path = FullPathOf(LongPathOf(FullPathOf(path)));
    out.fileName.assign(FileNameOf(out.path));
    out.target = std::move(url);
    std::wstring expandedIcon = iconFile.empty() ? std::wstring{} : ExpandEnvironment(iconFile);
    if (expandedIcon.empty() || !FileExists(expandedIcon)) {
        expandedIcon = DefaultUrlIconPath();
        iconIndex = 0;
    }
    out.iconPath = std::move(expandedIcon);
    out.iconIndex = iconIndex;
    const std::wstring fallback = StemOf(out.fileName);
    out.name = ShortcutDisplayName(out.path, fallback);
    if (out.name.empty())
        out.name = out.fileName;
    if (why)
        *why = DropRejection::None;
    return true;
}

std::wstring CleanWorkDir(std::wstring raw)
{
    raw = TrimWhitespace(std::move(raw));
    if (raw.size() >= 2 && raw.front() == L'"' && raw.back() == L'"')
        raw = TrimWhitespace(raw.substr(1, raw.size() - 2));
    return raw.empty() ? std::wstring{} : ExpandEnvironment(raw);
}

std::wstring KnownFolderPath(const KNOWNFOLDERID& id)
{
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) || !raw) {
        CoTaskMemFree(raw);
        return {};
    }
    std::wstring path = raw;
    CoTaskMemFree(raw);
    if (path.empty())
        return {};
    std::replace(path.begin(), path.end(), L'/', L'\\');
    while (path.size() > 3 && path.back() == L'\\')
        path.pop_back();
    return path;
}

struct RecycleSink : winrt::implements<RecycleSink, IFileOperationProgressSink> {
    // IFileOperation calls the sink on its own worker thread; the newly created Recycle Bin item
    // cannot be marshalled to the UI thread later, so its IDList is copied here, on that thread.
    std::vector<uint8_t> recyclePidl;

    HRESULT STDMETHODCALLTYPE StartOperations() noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreRenameItem(DWORD, IShellItem*, LPCWSTR) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD, IShellItem*) noexcept override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD, IShellItem*, HRESULT hrDelete, IShellItem* newlyCreated) noexcept override
    {
        if (FAILED(hrDelete) || !newlyCreated)
            return S_OK;
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHGetIDListFromObject(newlyCreated, &pidl)) && pidl) {
            const size_t bytes = ILGetSize(pidl);
            if (bytes > 0)
                recyclePidl.assign(reinterpret_cast<const uint8_t*>(pidl), reinterpret_cast<const uint8_t*>(pidl) + bytes);
            CoTaskMemFree(pidl);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreNewItem(DWORD, IShellItem*, LPCWSTR) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResetTimer() noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer() noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() noexcept override { return S_OK; }
};

struct UndoBatch {
    std::vector<UndoRecord> records;
    std::optional<desktop_system_icons::Snapshot> systemIcons;
};

struct UndoStore {
    std::map<std::wstring, UndoBatch> batches;
    uint64_t counter = 0;
};

UndoStore& Undos()
{
    static UndoStore store;
    return store;
}

bool RestoredTargetMatches(const ShortcutInfo& info)
{
    if (!FileIsRegularFile(info.path))
        return false;
    ShortcutInfo fresh;
    if (!ParseShortcutFile(info.path, fresh))
        return false;
    return TargetKey(fresh.target) == TargetKey(info.target);
}

} // namespace

DesktopDirs CurrentDesktopDirectories() { return {KnownFolderPath(FOLDERID_Desktop), KnownFolderPath(FOLDERID_PublicDesktop)}; }

std::wstring ExpandEnvironment(std::wstring_view value)
{
    if (value.empty() || value.find(L'%') == std::wstring_view::npos)
        return std::wstring(value);
    const std::wstring input(value);
    const DWORD needed = ExpandEnvironmentStringsW(input.c_str(), nullptr, 0);
    if (needed == 0)
        return input;
    std::wstring out(needed, L'\0');
    const DWORD copied = ExpandEnvironmentStringsW(input.c_str(), out.data(), needed);
    if (copied == 0 || copied > needed)
        return input;
    out.resize(copied - 1);
    return out;
}

bool HasLnkExtension(std::wstring_view path)
{
    const std::wstring_view name = FileNameOf(path);
    if (name.size() <= 4)
        return false;
    const std::wstring tail = FoldLower(std::wstring(name.substr(name.size() - 4)));
    return tail == L".lnk";
}

bool HasUrlExtension(std::wstring_view path)
{
    const std::wstring_view name = FileNameOf(path);
    if (name.size() <= 4)
        return false;
    const std::wstring tail = FoldLower(std::wstring(name.substr(name.size() - 4)));
    return tail == L".url";
}

bool IsDirectDesktopChild(std::wstring_view path, const DesktopDirs& dirs)
{
    const std::wstring full = FullPathOf(LongPathOf(FullPathOf(path)));
    const size_t slash = full.find_last_of(L"\\/");
    if (slash == std::wstring::npos || slash < 2)
        return false;
    std::wstring parent = full.substr(0, slash);
    if (parent.size() == 2 && parent[1] == L':')
        parent.push_back(L'\\');
    if (parent.empty())
        return false;
    const std::wstring parentKey = FolderCompareKey(parent);
    return (!dirs.user.empty() && parentKey == FolderCompareKey(dirs.user)) || (!dirs.common.empty() && parentKey == FolderCompareKey(dirs.common));
}

DropRejection CheckDroppedShortcutPath(std::wstring_view path, const DesktopDirs& dirs)
{
    if (path.empty())
        return DropRejection::NotShortcut;
    const std::wstring file(path);
    const DWORD attrs = GetFileAttributesW(file.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES)
        return DropRejection::Missing;
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return DropRejection::IsFolder;
    if (!HasLnkExtension(path) && !HasUrlExtension(path))
        return DropRejection::NotShortcut;
    if (!IsDirectDesktopChild(path, dirs))
        return DropRejection::NotDesktop;
    return DropRejection::None;
}

bool LooksLikeFilesystemPath(std::wstring_view path) { return IsDriveOrUnc(path); }

bool IsUrlTarget(std::wstring_view target) { return UrlSchemeLength(target) > 0; }

std::wstring TargetKey(std::wstring_view target)
{
    if (target.empty())
        return {};
    if (const size_t scheme = UrlSchemeLength(target); scheme > 0) {
        // Scheme and host are case-insensitive; the rest of a URL is kept as written.
        std::wstring out = FoldLower(std::wstring(target.substr(0, scheme)));
        const std::wstring_view rest = target.substr(scheme);
        if (rest.starts_with(L"//")) {
            const size_t hostEnd = rest.find_first_of(L"/?#", 2);
            const std::wstring_view host = rest.substr(0, hostEnd == std::wstring_view::npos ? rest.size() : hostEnd);
            out += FoldLower(std::wstring(host));
            out += std::wstring(rest.substr(host.size()));
        } else {
            out += std::wstring(rest);
        }
        return out;
    }
    std::wstring path = ExpandEnvironment(target);
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (IsDriveOrUnc(path)) {
        path = FullPathOf(path);
        path = LongPathOf(path);
    }
    std::wstring out;
    out.reserve(path.size());
    const bool unc = path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\';
    for (size_t i = 0; i < path.size(); ++i) {
        const wchar_t ch = path[i];
        if (ch == L'\\' && !out.empty() && out.back() == L'\\' && !(unc && out.size() < 2))
            continue;
        out.push_back(ch);
    }
    while (out.size() > 3 && out.back() == L'\\')
        out.pop_back();
    return FoldLower(std::move(out));
}

bool ParseShortcutFile(const std::wstring& path, ShortcutInfo& out, DropRejection* why)
{
    out = {};
    const auto fail = [&](DropRejection reason) {
        if (why)
            *why = reason;
        return false;
    };
    if (path.empty())
        return fail(DropRejection::NotShortcut);
    if (HasUrlExtension(path))
        return ParseUrlShortcutFile(path, out, why);

    winrt::com_ptr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.put()))) || !link)
        return fail(DropRejection::Unreadable);
    winrt::com_ptr<IPersistFile> persist;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(persist.put()))) || !persist)
        return fail(DropRejection::Unreadable);
    if (FAILED(persist->Load(path.c_str(), STGM_READ)))
        return fail(DropRejection::Unreadable);

    std::vector<wchar_t> buffer(kMaxPathBuffer, L'\0');
    std::wstring target;
    if (SUCCEEDED(link->GetPath(buffer.data(), int(buffer.size()), nullptr, SLGP_RAWPATH)) && buffer[0])
        target = ExpandEnvironment(buffer.data());
    if (!FileIsRegularFile(target)) {
        std::fill(buffer.begin(), buffer.end(), L'\0');
        if (SUCCEEDED(link->GetPath(buffer.data(), int(buffer.size()), nullptr, 0)) && buffer[0]) {
            const std::wstring resolved = ExpandEnvironment(buffer.data());
            if (FileIsRegularFile(resolved) || target.empty())
                target = resolved;
        }
    }
    winrt::com_ptr<IPropertyStore> props;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(props.put()))) && props) {
        if (!FileIsRegularFile(target)) {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            if (SUCCEEDED(props->GetValue(PKEY_Link_TargetParsingPath, &pv))) {
                if (pv.vt == VT_LPWSTR && pv.pwszVal) {
                    const std::wstring parsed = ExpandEnvironment(pv.pwszVal);
                    if (FileIsRegularFile(parsed))
                        target = parsed;
                }
                PropVariantClear(&pv);
            }
        }
    }
    if (!FileIsRegularFile(target))
        return fail(DropRejection::InvalidTarget);

    out.path = FullPathOf(LongPathOf(FullPathOf(path)));
    out.fileName.assign(FileNameOf(out.path));
    out.target = std::move(target);

    std::fill(buffer.begin(), buffer.end(), L'\0');
    if (SUCCEEDED(link->GetArguments(buffer.data(), int(buffer.size()))) && buffer[0])
        out.arguments = buffer.data();
    std::fill(buffer.begin(), buffer.end(), L'\0');
    if (SUCCEEDED(link->GetWorkingDirectory(buffer.data(), int(buffer.size()))) && buffer[0])
        out.workingDirectory = CleanWorkDir(buffer.data());
    std::fill(buffer.begin(), buffer.end(), L'\0');
    int iconIndex = 0;
    if (SUCCEEDED(link->GetIconLocation(buffer.data(), int(buffer.size()), &iconIndex)) && buffer[0]) {
        out.iconPath = ExpandEnvironment(buffer.data());
        out.iconIndex = iconIndex;
    }
    std::fill(buffer.begin(), buffer.end(), L'\0');
    if (SUCCEEDED(link->GetDescription(buffer.data(), int(buffer.size()))) && buffer[0])
        out.description = buffer.data();
    int showCmd = 0;
    if (SUCCEEDED(link->GetShowCmd(&showCmd)))
        out.showCmd = showCmd;
    if (props) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(props->GetValue(PKEY_AppUserModel_ID, &pv))) {
            if (pv.vt == VT_LPWSTR && pv.pwszVal)
                out.aumid = pv.pwszVal;
            PropVariantClear(&pv);
        }
    }

    const std::wstring fallback = StemOf(out.fileName);
    out.name = ShortcutDisplayName(out.path, fallback);
    if (out.name.empty())
        out.name = out.fileName;
    if (why)
        *why = DropRejection::None;
    return true;
}

bool ReadDesktopShortcut(std::wstring_view path, const DesktopDirs& dirs, ShortcutInfo& out, DropRejection* why)
{
    const DropRejection check = CheckDroppedShortcutPath(path, dirs);
    if (check != DropRejection::None) {
        if (why)
            *why = check;
        return false;
    }
    return ParseShortcutFile(std::wstring(path), out, why);
}

bool CreateShortcutFile(const ShortcutInfo& info, const std::wstring& path)
{
    if (path.empty() || info.target.empty())
        return false;
    winrt::com_ptr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.put()))) || !link)
        return false;
    link->SetPath(info.target.c_str());
    if (!info.arguments.empty())
        link->SetArguments(info.arguments.c_str());
    if (!info.workingDirectory.empty())
        link->SetWorkingDirectory(info.workingDirectory.c_str());
    if (!info.iconPath.empty())
        link->SetIconLocation(info.iconPath.c_str(), info.iconIndex);
    if (!info.description.empty())
        link->SetDescription(info.description.c_str());
    if (info.showCmd > 0)
        link->SetShowCmd(info.showCmd);
    if (!info.aumid.empty()) {
        if (winrt::com_ptr<IPropertyStore> props; SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(props.put()))) && props) {
            PROPVARIANT pv;
            if (SUCCEEDED(InitPropVariantFromString(info.aumid.c_str(), &pv))) {
                props->SetValue(PKEY_AppUserModel_ID, pv);
                PropVariantClear(&pv);
            }
            props->Commit();
        }
    }
    winrt::com_ptr<IPersistFile> persist;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(persist.put()))) || !persist)
        return false;
    if (FAILED(persist->Save(path.c_str(), FALSE)) || !FileIsRegularFile(path))
        return false;
    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, path.c_str(), nullptr);
    return true;
}

bool CreateUrlShortcutFile(const ShortcutInfo& info, const std::wstring& path)
{
    if (path.empty() || !IsUrlTarget(info.target))
        return false;
    std::wstring text = L"[InternetShortcut]\r\n";
    text += L"URL=" + info.target + L"\r\n";
    if (!info.iconPath.empty()) {
        text += L"IconFile=" + info.iconPath + L"\r\n";
        text += L"IconIndex=" + std::to_wstring(info.iconIndex) + L"\r\n";
    }
    std::vector<uint8_t> bytes;
    bytes.reserve(2 + text.size() * 2);
    bytes.push_back(0xFF);
    bytes.push_back(0xFE);
    for (const wchar_t ch : text) {
        const uint16_t unit = static_cast<uint16_t>(ch);
        bytes.push_back(uint8_t(unit & 0xFF));
        bytes.push_back(uint8_t(unit >> 8));
    }
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, bytes.data(), DWORD(bytes.size()), &written, nullptr);
    CloseHandle(file);
    if (!ok || written != DWORD(bytes.size()) || !FileIsRegularFile(path))
        return false;
    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, path.c_str(), nullptr);
    return true;
}

bool MoveShortcutToRecycleBin(const ShortcutInfo& shortcut, const DesktopDirs& dirs, UndoRecord& undo, DropRejection* why)
{
    ShortcutInfo fresh;
    DropRejection reason = DropRejection::None;
    if (!ReadDesktopShortcut(shortcut.path, dirs, fresh, &reason)) {
        if (why)
            *why = reason;
        return false;
    }
    // The file must still be the shortcut we read and added: same target path.
    if (TargetKey(fresh.target) != TargetKey(shortcut.target)) {
        if (why)
            *why = DropRejection::InvalidTarget;
        return false;
    }

    winrt::com_ptr<IFileOperation> op;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(op.put()))) || !op) {
        if (why)
            *why = DropRejection::Unreadable;
        return false;
    }
    op->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT);
    winrt::com_ptr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(fresh.path.c_str(), nullptr, IID_PPV_ARGS(item.put()))) || !item) {
        if (why)
            *why = DropRejection::Unreadable;
        return false;
    }
    winrt::com_ptr<RecycleSink> sink = winrt::make_self<RecycleSink>();
    DWORD cookie = 0;
    if (FAILED(op->Advise(sink.get(), &cookie)) || cookie == 0) {
        if (why)
            *why = DropRejection::Unreadable;
        return false;
    }
    HRESULT hr = op->DeleteItem(item.get(), nullptr);
    if (SUCCEEDED(hr))
        hr = op->PerformOperations();
    BOOL aborted = FALSE;
    op->GetAnyOperationsAborted(&aborted);
    op->Unadvise(cookie);
    if (FAILED(hr) || aborted || FileExists(fresh.path)) {
        if (why)
            *why = DropRejection::Unreadable;
        return false;
    }

    undo = {};
    undo.shortcut = std::move(fresh);
    undo.recyclePidl = sink->recyclePidl;
    if (why)
        *why = DropRejection::None;
    Log(L"launchpad: moved %s to the Recycle Bin", undo.shortcut.path.c_str());
    return true;
}

bool RestoreFromRecycleBin(const UndoRecord& undo)
{
    if (undo.recyclePidl.empty()) {
        Log(L"launchpad: no Recycle Bin idlist recorded for %s", undo.shortcut.path.c_str());
        return false;
    }
    const size_t slash = undo.shortcut.path.find_last_of(L"\\/");
    if (slash == std::wstring::npos || slash + 1 >= undo.shortcut.path.size())
        return false;
    const std::wstring folder = undo.shortcut.path.substr(0, slash);
    const std::wstring fileName = undo.shortcut.path.substr(slash + 1);
    void* memory = CoTaskMemAlloc(undo.recyclePidl.size());
    if (!memory)
        return false;
    std::copy(undo.recyclePidl.begin(), undo.recyclePidl.end(), static_cast<uint8_t*>(memory));
    winrt::com_ptr<IShellItem> recycleItem;
    const HRESULT itemHr = SHCreateItemFromIDList(static_cast<PCIDLIST_ABSOLUTE>(memory), IID_PPV_ARGS(recycleItem.put()));
    CoTaskMemFree(memory);
    if (FAILED(itemHr) || !recycleItem) {
        Log(L"launchpad: could not open Recycle Bin item for %s (0x%08lX)", undo.shortcut.path.c_str(), static_cast<unsigned long>(itemHr));
        return false;
    }
    winrt::com_ptr<IShellItem> destination;
    if (FAILED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(destination.put()))) || !destination) {
        Log(L"launchpad: could not open desktop folder %s for restore", folder.c_str());
        return false;
    }
    winrt::com_ptr<IFileOperation> op;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(op.put()))) || !op)
        return false;
    op->SetOperationFlags(FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT);
    HRESULT hr = op->MoveItem(recycleItem.get(), destination.get(), fileName.c_str(), nullptr);
    if (SUCCEEDED(hr))
        hr = op->PerformOperations();
    BOOL aborted = FALSE;
    op->GetAnyOperationsAborted(&aborted);
    if (FAILED(hr) || aborted || !RestoredTargetMatches(undo.shortcut)) {
        Log(L"launchpad: Recycle Bin restore failed for %s (0x%08lX, aborted %d)", undo.shortcut.path.c_str(), static_cast<unsigned long>(hr), int(aborted));
        return false;
    }
    return true;
}

bool RecreateShortcutFile(const ShortcutInfo& info, std::wstring* restoredPath)
{
    if (info.target.empty())
        return false;
    const bool urlShortcut = HasUrlExtension(info.path) || IsUrlTarget(info.target);
    if (urlShortcut ? !IsUrlTarget(info.target) : !FileIsRegularFile(info.target))
        return false;
    const std::wstring extension = urlShortcut ? L".url" : L".lnk";
    std::wstring original = info.path;
    if (original.empty() || !(urlShortcut ? HasUrlExtension(original) : HasLnkExtension(original))) {
        const std::wstring dir = KnownFolderPath(FOLDERID_Desktop);
        if (dir.empty())
            return false;
        original = dir + L"\\" + (info.fileName.empty() ? StemOf(info.name) + extension : info.fileName);
    }
    const size_t slash = original.find_last_of(L"\\/");
    const std::wstring dir = slash == std::wstring::npos ? std::wstring{} : original.substr(0, slash);
    const std::wstring fileName = std::wstring(FileNameOf(original));
    const std::wstring stem = StemOf(fileName);
    if (dir.empty() || stem.empty())
        return false;
    std::wstring candidate = original;
    for (int suffix = 2; FileExists(candidate) && suffix < 1000; ++suffix)
        candidate = dir + L"\\" + stem + L" (" + std::to_wstring(suffix) + L")" + extension;
    if (FileExists(candidate))
        return false;
    const bool created = urlShortcut ? CreateUrlShortcutFile(info, candidate) : CreateShortcutFile(info, candidate);
    if (!created)
        return false;
    if (restoredPath)
        *restoredPath = candidate;
    Log(L"launchpad: rebuilt desktop shortcut %s", candidate.c_str());
    return true;
}

bool RestoreShortcut(const UndoRecord& undo, std::wstring* restoredPath)
{
    if (RestoredTargetMatches(undo.shortcut)) {
        if (restoredPath)
            *restoredPath = undo.shortcut.path;
        return true;
    }
    if (RestoreFromRecycleBin(undo)) {
        if (restoredPath)
            *restoredPath = undo.shortcut.path;
        Log(L"launchpad: restored %s from the Recycle Bin", undo.shortcut.path.c_str());
        return true;
    }
    return RecreateShortcutFile(undo.shortcut, restoredPath);
}

namespace {

constexpr uint32_t kUndoManifestMagic = 0x53525541; // "AURS"
constexpr uint32_t kUndoManifestVersion = 1;
constexpr uint32_t kMaxManifestRecords = 4096;

bool WriteManifestBytes(HANDLE file, const void* data, size_t size)
{
    const auto* bytes = static_cast<const uint8_t*>(data);
    while (size > 0) {
        const DWORD chunk = static_cast<DWORD>((std::min)(size, size_t(1) << 20));
        DWORD written = 0;
        if (!WriteFile(file, bytes, chunk, &written, nullptr) || written == 0)
            return false;
        bytes += written;
        size -= written;
    }
    return true;
}

bool ReadManifestBytes(HANDLE file, void* data, size_t size)
{
    auto* bytes = static_cast<uint8_t*>(data);
    while (size > 0) {
        const DWORD chunk = static_cast<DWORD>((std::min)(size, size_t(1) << 20));
        DWORD read = 0;
        if (!ReadFile(file, bytes, chunk, &read, nullptr) || read == 0)
            return false;
        bytes += read;
        size -= read;
    }
    return true;
}

bool WriteManifestString(HANDLE file, const std::wstring& text)
{
    const uint32_t length = static_cast<uint32_t>(text.size());
    if (!WriteManifestBytes(file, &length, sizeof(length)))
        return false;
    return length == 0 || WriteManifestBytes(file, text.data(), size_t(length) * sizeof(wchar_t));
}

bool ReadManifestString(HANDLE file, std::wstring& text)
{
    uint32_t length = 0;
    if (!ReadManifestBytes(file, &length, sizeof(length)) || length > kMaxPathBuffer)
        return false;
    text.resize(length);
    return length == 0 || ReadManifestBytes(file, text.data(), size_t(length) * sizeof(wchar_t));
}

bool WriteUndoManifestFile(const std::wstring& path, const std::vector<UndoRecord>& records)
{
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    bool ok = WriteManifestBytes(file, &kUndoManifestMagic, sizeof(kUndoManifestMagic)) &&
              WriteManifestBytes(file, &kUndoManifestVersion, sizeof(kUndoManifestVersion));
    const uint32_t count = static_cast<uint32_t>(records.size());
    ok = ok && WriteManifestBytes(file, &count, sizeof(count));
    if (ok) {
        for (const UndoRecord& record : records) {
            const ShortcutInfo& s = record.shortcut;
            ok = ok && WriteManifestString(file, s.path) && WriteManifestString(file, s.fileName) && WriteManifestString(file, s.name) &&
                 WriteManifestString(file, s.target) && WriteManifestString(file, s.arguments) && WriteManifestString(file, s.workingDirectory) &&
                 WriteManifestString(file, s.iconPath) && WriteManifestString(file, s.description) && WriteManifestString(file, s.aumid);
            const int32_t numbers[2] = {static_cast<int32_t>(s.iconIndex), static_cast<int32_t>(s.showCmd)};
            ok = ok && WriteManifestBytes(file, numbers, sizeof(numbers));
            const uint32_t pidlSize = static_cast<uint32_t>(record.recyclePidl.size());
            ok =
                ok && WriteManifestBytes(file, &pidlSize, sizeof(pidlSize)) && (pidlSize == 0 || WriteManifestBytes(file, record.recyclePidl.data(), pidlSize));
        }
    }
    CloseHandle(file);
    if (!ok)
        DeleteFileW(path.c_str());
    return ok;
}

bool ReadUndoManifestFile(const std::wstring& path, std::vector<UndoRecord>& records)
{
    records.clear();
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    uint32_t magic = 0, version = 0, count = 0;
    bool ok = ReadManifestBytes(file, &magic, sizeof(magic)) && ReadManifestBytes(file, &version, sizeof(version)) &&
              ReadManifestBytes(file, &count, sizeof(count)) && magic == kUndoManifestMagic && version == kUndoManifestVersion && count <= kMaxManifestRecords;
    for (uint32_t i = 0; ok && i < count; ++i) {
        UndoRecord record;
        ShortcutInfo& s = record.shortcut;
        ok = ReadManifestString(file, s.path) && ReadManifestString(file, s.fileName) && ReadManifestString(file, s.name) &&
             ReadManifestString(file, s.target) && ReadManifestString(file, s.arguments) && ReadManifestString(file, s.workingDirectory) &&
             ReadManifestString(file, s.iconPath) && ReadManifestString(file, s.description) && ReadManifestString(file, s.aumid);
        int32_t numbers[2] = {};
        ok = ok && ReadManifestBytes(file, numbers, sizeof(numbers));
        s.iconIndex = numbers[0];
        s.showCmd = numbers[1];
        uint32_t pidlSize = 0;
        ok = ok && ReadManifestBytes(file, &pidlSize, sizeof(pidlSize)) && pidlSize <= (1u << 20);
        if (ok && pidlSize > 0) {
            record.recyclePidl.resize(pidlSize);
            ok = ReadManifestBytes(file, record.recyclePidl.data(), pidlSize);
        }
        if (ok)
            records.push_back(std::move(record));
    }
    CloseHandle(file);
    if (!ok)
        records.clear();
    return ok;
}

std::wstring SelfExecutablePath()
{
    std::wstring buffer(kMaxPathBuffer, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size())
        return {};
    buffer.resize(length);
    return buffer;
}

// The public desktop lets a standard user delete shortcuts but not create files there. When the
// in-process restore leaves records behind, one elevated copy of this executable puts them back.
bool RestoreBatchElevated(const std::vector<UndoRecord>& records)
{
    if (records.empty())
        return true;
    const std::wstring exe = SelfExecutablePath();
    wchar_t tempDir[kMaxPathBuffer]{};
    const DWORD dirLength = GetTempPathW(static_cast<DWORD>(std::size(tempDir)), tempDir);
    if (exe.empty() || dirLength == 0 || dirLength >= std::size(tempDir))
        return false;
    const std::wstring manifest =
        std::wstring(tempDir) + L"atrium-restore-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".bin";
    if (!WriteUndoManifestFile(manifest, records))
        return false;
    const std::wstring parameters = L"--restore-desktop-shortcuts \"" + manifest + L"\"";
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = exe.c_str();
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;
    bool restored = false;
    if (ShellExecuteExW(&info) && info.hProcess) {
        if (WaitForSingleObject(info.hProcess, 30000) == WAIT_OBJECT_0) {
            DWORD exitCode = 1;
            restored = GetExitCodeProcess(info.hProcess, &exitCode) && exitCode == 0;
        }
        CloseHandle(info.hProcess);
    } else {
        Log(L"launchpad: elevated restore did not start (%lu)", GetLastError());
    }
    DeleteFileW(manifest.c_str());
    return restored;
}

} // namespace

std::wstring RememberUndo(std::vector<UndoRecord> records, std::optional<desktop_system_icons::Snapshot> systemIcons)
{
    UndoStore& store = Undos();
    const uint64_t id = ++store.counter;
    const std::wstring token = L"lp-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(id);
    store.batches.emplace(token, UndoBatch{std::move(records), std::move(systemIcons)});
    while (store.batches.size() > kMaxUndoBatches)
        store.batches.erase(store.batches.begin());
    return token;
}

bool UndoByToken(std::wstring_view token)
{
    if (token.empty())
        return false;
    UndoStore& store = Undos();
    const auto it = store.batches.find(std::wstring(token));
    if (it == store.batches.end())
        return false;
    bool iconsRestored = true;
    if (it->second.systemIcons) {
        iconsRestored = desktop_system_icons::RestoreSystemIcons(*it->second.systemIcons, true);
        if (iconsRestored)
            it->second.systemIcons.reset();
        else
            Log(L"launchpad: undo could not restore the desktop system icons");
    }
    std::vector<UndoRecord> pending;
    for (const UndoRecord& record : it->second.records) {
        if (!RestoreShortcut(record))
            pending.push_back(record);
    }
    if (!pending.empty() && RestoreBatchElevated(pending))
        std::erase_if(pending, [](const UndoRecord& record) { return RestoredTargetMatches(record.shortcut); });
    const bool all = iconsRestored && pending.empty();
    if (all)
        store.batches.erase(it);
    Log(L"launchpad: undo %s %s", all ? L"succeeded" : L"incomplete", std::wstring(token).c_str());
    return all;
}

bool SaveUndoManifest(const std::wstring& path, const std::vector<UndoRecord>& records) { return WriteUndoManifestFile(path, records); }

int RunUndoHelper(const std::wstring& manifestPath)
{
    std::vector<UndoRecord> records;
    if (!ReadUndoManifestFile(manifestPath, records)) {
        Log(L"launchpad: elevated undo manifest unreadable: %s", manifestPath.c_str());
        return 2;
    }
    size_t restored = 0;
    for (const UndoRecord& record : records) {
        if (RestoreShortcut(record))
            ++restored;
        else
            Log(L"launchpad: elevated undo could not restore %s", record.shortcut.path.c_str());
    }
    Log(L"launchpad: elevated undo restored %zu of %zu shortcut(s)", restored, records.size());
    return restored == records.size() ? 0 : 1;
}

ShortcutDropPlan PlanDesktopShortcutPaths(const std::vector<std::wstring>& paths, const DesktopDirs& dirs, const TargetExistsFn& targetExists)
{
    ShortcutDropPlan plan;
    if (paths.empty()) {
        plan.rejection = DropRejection::NotShortcut;
        return plan;
    }
    if (paths.size() > kMaxDropShortcuts) {
        plan.rejection = DropRejection::TooMany;
        return plan;
    }
    std::vector<ShortcutDropItem> items;
    items.reserve(paths.size());
    std::set<std::wstring> batchKeys;
    size_t newCount = 0;
    for (const std::wstring& path : paths) {
        ShortcutInfo info;
        DropRejection why = DropRejection::None;
        if (!ReadDesktopShortcut(path, dirs, info, &why)) {
            plan.rejection = why;
            plan.rejectedPath = path;
            return plan;
        }
        const std::wstring key = TargetKey(info.target);
        const bool exists = (targetExists && targetExists(key)) || batchKeys.contains(key);
        batchKeys.insert(key);
        ShortcutDropItem item;
        item.shortcut = std::move(info);
        item.targetKey = key;
        item.isNew = !exists;
        if (item.isNew)
            ++newCount;
        items.push_back(std::move(item));
    }
    plan.kind = newCount > 0 ? ShortcutDropKind::Add : ShortcutDropKind::Merge;
    plan.newCount = newCount;
    plan.items = std::move(items);
    return plan;
}

ShortcutDropPlan PlanDesktopShortcutDrop(IDataObject* data, const DesktopDirs& dirs, const TargetExistsFn& targetExists)
{
    ShortcutDropPlan plan;
    if (!data || !drop_target::HasFileDropData(data)) {
        plan.rejection = DropRejection::NotShortcut;
        return plan;
    }
    return PlanDesktopShortcutPaths(drop_target::ExtractPathsFromDataObject(data), dirs, targetExists);
}

ShortcutDropOutcome RunDesktopShortcutPaths(const std::vector<std::wstring>& paths, const DesktopDirs& dirs, const TargetExistsFn& targetExists,
                                            const CanAddShortcutsFn& canAdd, const AddShortcutsFn& addNew)
{
    ShortcutDropOutcome outcome;
    outcome.plan = PlanDesktopShortcutPaths(paths, dirs, targetExists);
    if (outcome.plan.kind == ShortcutDropKind::None) {
        outcome.rejection = outcome.plan.rejection;
        outcome.rejectedPath = outcome.plan.rejectedPath;
        return outcome;
    }
    if (outcome.plan.newCount > 0 && canAdd && !canAdd(outcome.plan.newCount)) {
        outcome.rejection = DropRejection::TooMany;
        outcome.plan.kind = ShortcutDropKind::None;
        return outcome;
    }

    // Moving each shortcut to the Recycle Bin re-validates it first; if one fails, put the earlier ones back.
    std::vector<UndoRecord> moved;
    moved.reserve(outcome.plan.items.size());
    for (const ShortcutDropItem& item : outcome.plan.items) {
        UndoRecord record;
        DropRejection why = DropRejection::None;
        if (!MoveShortcutToRecycleBin(item.shortcut, dirs, record, &why)) {
            Log(L"launchpad: could not recycle %s (reason %d); undoing %zu earlier move(s)", item.shortcut.path.c_str(), int(why), moved.size());
            for (const UndoRecord& done : moved) {
                if (!RestoreShortcut(done))
                    Log(L"launchpad: rollback could not restore %s", done.shortcut.path.c_str());
            }
            outcome.rejection = why;
            outcome.rejectedPath = item.shortcut.path;
            outcome.plan.kind = ShortcutDropKind::None;
            return outcome;
        }
        moved.push_back(std::move(record));
    }

    std::vector<ShortcutInfo> added;
    added.reserve(outcome.plan.newCount);
    for (const ShortcutDropItem& item : outcome.plan.items)
        if (item.isNew)
            added.push_back(item.shortcut);
    if (!added.empty() && addNew && !addNew(added)) {
        for (const UndoRecord& done : moved) {
            if (!RestoreShortcut(done))
                Log(L"launchpad: rollback could not restore %s", done.shortcut.path.c_str());
        }
        outcome.rejection = DropRejection::TooMany;
        outcome.plan.kind = ShortcutDropKind::None;
        return outcome;
    }

    outcome.moved = std::move(moved);
    outcome.undoToken = RememberUndo(outcome.moved);
    outcome.succeeded = true;
    return outcome;
}

ShortcutDropOutcome RunDesktopShortcutDrop(IDataObject* data, const DesktopDirs& dirs, const TargetExistsFn& targetExists, const CanAddShortcutsFn& canAdd,
                                           const AddShortcutsFn& addNew)
{
    if (!data || !drop_target::HasFileDropData(data)) {
        ShortcutDropOutcome outcome;
        outcome.rejection = DropRejection::NotShortcut;
        return outcome;
    }
    return RunDesktopShortcutPaths(drop_target::ExtractPathsFromDataObject(data), dirs, targetExists, canAdd, addNew);
}

std::vector<std::wstring> ListDesktopShortcutFiles(const DesktopDirs& dirs)
{
    std::vector<std::wstring> paths;
    std::set<std::wstring> folders;
    for (const std::wstring& dir : {dirs.user, dirs.common}) {
        if (dir.empty() || !folders.insert(FolderCompareKey(dir)).second)
            continue;
        WIN32_FIND_DATAW data{};
        const HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &data);
        if (find == INVALID_HANDLE_VALUE)
            continue;
        do {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                continue;
            const std::wstring name = data.cFileName;
            if (!HasLnkExtension(name) && !HasUrlExtension(name))
                continue;
            paths.push_back(dir + L"\\" + name);
        } while (FindNextFileW(find, &data) != FALSE);
        FindClose(find);
    }
    std::sort(paths.begin(), paths.end(), [](const std::wstring& a, const std::wstring& b) { return FoldLower(a) < FoldLower(b); });
    return paths;
}

ShortcutImportOutcome RunDesktopShortcutImport(const DesktopDirs& dirs, const TargetExistsFn& targetExists, const CanAddShortcutsFn& canAdd,
                                               const AddShortcutsFn& addNew, const ShortcutImportOptions& options)
{
    ShortcutImportOutcome outcome;
    const std::vector<std::wstring> candidates = ListDesktopShortcutFiles(dirs);
    outcome.scanned = candidates.size();

    // Each shortcut is judged on its own: a broken one, or one Launchpad has no room for, stays put
    // while the rest of the desktop is still imported.
    struct Accepted {
        ShortcutInfo shortcut;
        bool isNew = false;
    };
    std::vector<Accepted> accepted;
    accepted.reserve(candidates.size());
    std::set<std::wstring> batchKeys;
    size_t pendingNew = 0;
    for (const std::wstring& path : candidates) {
        ShortcutInfo info;
        DropRejection why = DropRejection::None;
        if (!ReadDesktopShortcut(path, dirs, info, &why)) {
            ++outcome.skipped;
            Log(L"launchpad: import skipped %s (reason %d)", path.c_str(), int(why));
            continue;
        }
        const std::wstring key = TargetKey(info.target);
        const bool exists = (targetExists && targetExists(key)) || batchKeys.contains(key);
        if (!exists && canAdd && !canAdd(pendingNew + 1)) {
            ++outcome.skipped;
            Log(L"launchpad: import skipped %s (Launchpad full)", path.c_str());
            continue;
        }
        batchKeys.insert(key);
        if (!exists)
            ++pendingNew;
        accepted.push_back({std::move(info), !exists});
    }

    std::vector<UndoRecord> moved;
    moved.reserve(accepted.size());
    std::vector<ShortcutInfo> added;
    for (const Accepted& item : accepted) {
        UndoRecord record;
        DropRejection why = DropRejection::None;
        if (!MoveShortcutToRecycleBin(item.shortcut, dirs, record, &why)) {
            ++outcome.skipped;
            Log(L"launchpad: import could not recycle %s (reason %d)", item.shortcut.path.c_str(), int(why));
            continue;
        }
        if (item.isNew)
            added.push_back(item.shortcut);
        else
            ++outcome.existing;
        moved.push_back(std::move(record));
    }

    if (!added.empty() && addNew && !addNew(added)) {
        for (const UndoRecord& done : moved) {
            if (!RestoreShortcut(done))
                Log(L"launchpad: import rollback could not restore %s", done.shortcut.path.c_str());
        }
        outcome.existing = 0;
        outcome.skipped += moved.size();
        Log(L"launchpad: import rolled back %zu move(s): Launchpad refused the new shortcuts", moved.size());
        return outcome;
    }
    outcome.added = added.size();
    outcome.moved = std::move(moved);
    std::optional<desktop_system_icons::Snapshot> iconsSnapshot;
    if (options.hideSystemIcons) {
        outcome.systemIconsRequested = true;
        const desktop_system_icons::HideResult hidden = desktop_system_icons::HideSystemIcons(options.systemIcons);
        if (hidden.succeeded) {
            outcome.hiddenSystemIcons = hidden.hidden;
            outcome.alreadyHiddenSystemIcons = hidden.alreadyHidden;
            outcome.systemIconsChanged = hidden.changed;
            if (hidden.changed)
                iconsSnapshot = hidden.snapshot;
        } else {
            Log(L"launchpad: desktop system icons could not be hidden");
        }
    }
    if (!outcome.moved.empty() || iconsSnapshot)
        outcome.undoToken = RememberUndo(outcome.moved, std::move(iconsSnapshot));
    return outcome;
}

} // namespace atrium::desktop_shortcut

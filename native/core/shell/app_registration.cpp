#include "shell/app_registration.h"

#include "log.h"
#include "settings.h"

#include <windows.h>
#include <shlobj.h>
#include <propkey.h>
#include <propvarutil.h>

#include <winrt/base.h>

namespace atrium {

namespace {

constexpr auto kRegistration = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AtriumGlass";
constexpr auto kLegacyRegistration = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Atrium";

std::wstring ReadRegString(HKEY key, const wchar_t* name)
{
    wchar_t value[1024]{};
    DWORD bytes = sizeof(value);
    return key && RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, value, &bytes) == ERROR_SUCCESS ? std::wstring(value) : std::wstring();
}

std::wstring ReadInstallLocation(const wchar_t* path)
{
    HKEY key = nullptr;
    std::wstring value;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        value = ReadRegString(key, L"InstallLocation");
        RegCloseKey(key);
    }
    return value;
}

void RemoveLegacyRegistration() { (void)RegDeleteTreeW(HKEY_CURRENT_USER, kLegacyRegistration); }

bool IsOwnExecutable(const std::wstring& path, const std::wstring& directory, const std::wstring& previousDirectory, const std::wstring& exe)
{
    if (path.empty())
        return false;
    if (_wcsicmp(path.c_str(), exe.c_str()) == 0)
        return true;
    for (const std::wstring* dir : {&directory, &previousDirectory}) {
        if (dir->empty())
            continue;
        for (const wchar_t* name : {L"AtriumGlass.exe", L"Atrium.exe", L"Atrium.Core.exe"})
            if (_wcsicmp(path.c_str(), (*dir + L"\\" + name).c_str()) == 0)
                return true;
    }
    return false;
}

std::wstring SyncUninstallRegistry(const std::wstring& directory, const std::wstring& exe)
{
    const std::pair<const wchar_t*, std::wstring> fields[] = {
        {L"DisplayName", L"Atrium Glass"},
        {L"Publisher", L"Atrium Glass contributors"},
        {L"InstallLocation", directory},
        {L"DisplayIcon", L"\"" + exe + L"\",0"},
        {L"UninstallString", L"\"" + exe + L"\" --uninstall"},
        {L"URLInfoAbout", L"https://github.com/wudixgdawang112/atrium-glass"},
    };
    HKEY key = nullptr;
    bool changed = RegOpenKeyExW(HKEY_CURRENT_USER, kRegistration, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS;
    std::wstring previousDirectory = ReadRegString(key, L"InstallLocation");
    if (key) {
        for (const auto& [name, value] : fields)
            changed |= ReadRegString(key, name) != value;
        for (const wchar_t* name : {L"NoModify", L"NoRepair"}) {
            DWORD value = 0, bytes = sizeof(value);
            changed |= RegGetValueW(key, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value, &bytes) != ERROR_SUCCESS || value != 1;
        }
        DWORD bytes = 0;
        changed |= RegQueryValueExW(key, L"DisplayVersion", nullptr, nullptr, nullptr, &bytes) == ERROR_SUCCESS;
        RegCloseKey(key);
        key = nullptr;
    }
    if (previousDirectory.empty())
        previousDirectory = ReadInstallLocation(kLegacyRegistration);
    if (!changed) {
        RemoveLegacyRegistration();
        return previousDirectory;
    }
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegistration, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        bool ok = true;
        for (const auto& [name, value] : fields)
            ok &= RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), DWORD((value.size() + 1) * sizeof(wchar_t))) ==
                  ERROR_SUCCESS;
        RegDeleteValueW(key, L"DisplayVersion");
        const DWORD one = 1;
        for (const wchar_t* name : {L"NoModify", L"NoRepair"})
            ok &= RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one)) == ERROR_SUCCESS;
        RegCloseKey(key);
        Log(ok ? L"app: registered Atrium Glass in Installed apps (%s)" : L"app: could not write all application information (%s)", directory.c_str());
        if (ok)
            RemoveLegacyRegistration();
    } else {
        Log(L"app: could not register Atrium Glass in Installed apps");
    }
    return previousDirectory;
}

void RemoveLegacyShortcut(IShellLinkW& link, const std::wstring& shortcut, const std::wstring& directory, const std::wstring& previousDirectory,
                          const std::wstring& exe)
{
    if (shortcut.empty())
        return;
    winrt::com_ptr<IPersistFile> file;
    if (FAILED(link.QueryInterface(IID_PPV_ARGS(file.put()))) || FAILED(file->Load(shortcut.c_str(), STGM_READ)))
        return;
    wchar_t target[MAX_PATH]{};
    link.GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH);
    if (IsOwnExecutable(target, directory, previousDirectory, exe) && DeleteFileW(shortcut.c_str()))
        SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, shortcut.c_str(), nullptr);
}

bool ShortcutIconNeedsRepair(const wchar_t* iconPath, int iconIndex, const std::wstring& exe, const wchar_t* oldTarget, const std::wstring& directory,
                             const std::wstring& previousDirectory)
{
    if (!iconPath || !*iconPath)
        return true;
    if (_wcsicmp(iconPath, exe.c_str()) == 0)
        return iconIndex != 0;
    if (oldTarget && *oldTarget && _wcsicmp(iconPath, oldTarget) == 0)
        return true;
    if (IsOwnExecutable(iconPath, directory, previousDirectory, exe))
        return true;
    wchar_t expanded[MAX_PATH]{};
    const DWORD n = ExpandEnvironmentStringsW(iconPath, expanded, MAX_PATH);
    const wchar_t* checkPath = (n > 0 && n <= MAX_PATH) ? expanded : iconPath;
    return GetFileAttributesW(checkPath) == INVALID_FILE_ATTRIBUTES;
}

void SyncStartMenuShortcut(const std::wstring& directory, const std::wstring& exe, const std::wstring& previousDirectory)
{
    PWSTR programs = nullptr;
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_Programs, KF_FLAG_DEFAULT, nullptr, &programs);
    std::wstring shortcut = programs ? std::wstring(programs) + L"\\Atrium Glass.lnk" : L"";
    std::wstring legacyCore = programs ? std::wstring(programs) + L"\\Atrium.Core.lnk" : L"";
    std::wstring legacyOld = programs ? std::wstring(programs) + L"\\Atrium.lnk" : L"";
    CoTaskMemFree(programs);
    winrt::com_ptr<IShellLinkW> link;
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.put()));
    bool existing = SUCCEEDED(hr) && SUCCEEDED(link.as<IPersistFile>()->Load(shortcut.c_str(), STGM_READ));
    wchar_t oldTarget[MAX_PATH]{}, workingDirectory[MAX_PATH]{}, iconPath[MAX_PATH]{};
    int iconIndex = 0;
    if (existing) {
        link->GetPath(oldTarget, MAX_PATH, nullptr, SLGP_RAWPATH);
        if (_wcsicmp(oldTarget, exe.c_str()) == 0) {
            link->GetIconLocation(iconPath, MAX_PATH, &iconIndex);
            if (!ShortcutIconNeedsRepair(iconPath, iconIndex, exe, oldTarget, directory, previousDirectory)) {
                RemoveLegacyShortcut(*link, legacyCore, directory, previousDirectory, exe);
                RemoveLegacyShortcut(*link, legacyOld, directory, previousDirectory, exe);
                return; // leave the user's shortcut exactly as it is
            }
            hr = link.as<IPersistFile>()->Load(shortcut.c_str(), STGM_READWRITE);
            if (SUCCEEDED(hr))
                hr = link->SetIconLocation(exe.c_str(), 0);
            if (SUCCEEDED(hr))
                hr = link.as<IPersistFile>()->Save(shortcut.c_str(), TRUE);
            if (SUCCEEDED(hr))
                SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, shortcut.c_str(), nullptr);
            else
                Log(L"app: could not repair start menu shortcut icon (0x%08X)", unsigned(hr));
            RemoveLegacyShortcut(*link, legacyCore, directory, previousDirectory, exe);
            RemoveLegacyShortcut(*link, legacyOld, directory, previousDirectory, exe);
            return;
        }
        if (!IsOwnExecutable(oldTarget, directory, previousDirectory, exe))
            return;
        hr = link.as<IPersistFile>()->Load(shortcut.c_str(), STGM_READWRITE);
        link->GetWorkingDirectory(workingDirectory, MAX_PATH);
        link->GetIconLocation(iconPath, MAX_PATH, &iconIndex);
    }
    if (SUCCEEDED(hr))
        hr = link->SetPath(exe.c_str());
    if (SUCCEEDED(hr) && (!existing || !*workingDirectory || _wcsicmp(workingDirectory, previousDirectory.c_str()) == 0))
        hr = link->SetWorkingDirectory(directory.c_str());
    if (SUCCEEDED(hr) && (!existing || ShortcutIconNeedsRepair(iconPath, iconIndex, exe, oldTarget, directory, previousDirectory)))
        hr = link->SetIconLocation(exe.c_str(), 0);
    if (SUCCEEDED(hr)) {
        auto properties = link.as<IPropertyStore>();
        PROPVARIANT id{};
        hr = InitPropVariantFromString(kAppId, &id);
        if (SUCCEEDED(hr))
            hr = properties->SetValue(PKEY_AppUserModel_ID, id);
        PropVariantClear(&id);
        if (SUCCEEDED(hr))
            hr = properties->Commit();
    }
    if (SUCCEEDED(hr))
        hr = link.as<IPersistFile>()->Save(shortcut.c_str(), TRUE);
    if (FAILED(hr)) {
        Log(L"app: could not register the start menu shortcut (0x%08X)", unsigned(hr));
        return;
    }
    SHChangeNotify(existing ? SHCNE_UPDATEITEM : SHCNE_CREATE, SHCNF_PATHW, shortcut.c_str(), nullptr);
    RemoveLegacyShortcut(*link, legacyCore, directory, previousDirectory, exe);
    RemoveLegacyShortcut(*link, legacyOld, directory, previousDirectory, exe);
}

} // namespace

bool IsRegisteredApplication(const std::wstring& directory)
{
    for (const wchar_t* path : {kRegistration, kLegacyRegistration}) {
        const std::wstring value = ReadInstallLocation(path);
        if (!value.empty() && _wcsicmp(value.c_str(), directory.c_str()) == 0)
            return true;
    }
    return false;
}

void RegisterApplication(const std::wstring& directory)
{
    if (IsDevelopmentBuild())
        return;
    const std::wstring exe = directory + L"\\AtriumGlass.exe";
    const std::wstring uninstall = directory + L"\\Uninstall.ps1";
    if (GetFileAttributesW(uninstall.c_str()) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW((directory + L"\\Settings\\Atrium.Settings.exe").c_str()) == INVALID_FILE_ATTRIBUTES)
        return; // a native-only development build is not an installed app

    const std::wstring previousDirectory = SyncUninstallRegistry(directory, exe);
    SyncStartMenuShortcut(directory, exe, previousDirectory);
}

} // namespace atrium

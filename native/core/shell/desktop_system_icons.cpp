#include "shell/desktop_system_icons.h"

#include "log.h"

#include <shlobj.h>

#include <algorithm>
#include <cstring>

namespace atrium::desktop_system_icons {

namespace {

constexpr SystemIcon kSystemIcons[] = {
    {L"This PC", L"{20D04FE0-3AEA-1069-A2D8-08002B30309D}"},
    {L"Control Panel", L"{5399E694-6CE5-4D6C-8FCE-1D8870FDCBA0}"},
    {L"User Files", L"{59031a47-3f72-44a7-89c5-5595fe6b30ee}"},
    {L"Network", L"{018D5C66-4533-4307-9B53-224DE2ED1FE6}"},
    {L"Recycle Bin", L"{645FF040-5081-101B-9F08-00AA002F954E}"},
};

std::wstring JoinPath(const std::wstring& base, const wchar_t* child)
{
    if (base.empty())
        return child;
    return base.back() == L'\\' ? base + child : base + L"\\" + child;
}

class RegKey {
public:
    RegKey() = default;
    ~RegKey() { Reset(); }
    RegKey(const RegKey&) = delete;
    RegKey& operator=(const RegKey&) = delete;

    HKEY Get() const { return key_; }
    HKEY* Put()
    {
        Reset();
        return &key_;
    }
    void Reset()
    {
        if (key_) {
            RegCloseKey(key_);
            key_ = nullptr;
        }
    }

private:
    HKEY key_ = nullptr;
};

bool QueryValue(HKEY key, const wchar_t* name, RegistryValue& out)
{
    out = {};
    DWORD type = 0;
    DWORD size = 0;
    LSTATUS status = RegQueryValueExW(key, name, nullptr, &type, nullptr, &size);
    if (status == ERROR_FILE_NOT_FOUND)
        return true;
    if (status != ERROR_SUCCESS)
        return false;
    std::vector<uint8_t> data(size);
    if (size > 0) {
        status = RegQueryValueExW(key, name, nullptr, &type, data.data(), &size);
        if (status != ERROR_SUCCESS)
            return false;
        data.resize(size);
    }
    out.present = true;
    out.type = type;
    out.data = std::move(data);
    if (type == REG_DWORD && out.data.size() == sizeof(DWORD))
        std::memcpy(&out.dword, out.data.data(), sizeof(DWORD));
    return true;
}

bool OpenExisting(const std::wstring& path, REGSAM access, RegKey& key, bool& exists)
{
    exists = false;
    const LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, access, key.Put());
    if (status == ERROR_FILE_NOT_FOUND)
        return true;
    if (status != ERROR_SUCCESS)
        return false;
    exists = true;
    return true;
}

bool SameValue(const RegistryValue& a, const RegistryValue& b)
{
    return a.present == b.present && (!a.present || (a.type == b.type && a.data == b.data));
}

bool DeleteValue(HKEY key, const wchar_t* name)
{
    const LSTATUS status = RegDeleteValueW(key, name);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

bool WriteValue(HKEY key, const wchar_t* name, const RegistryValue& value)
{
    if (!value.present)
        return DeleteValue(key, name);
    return RegSetValueExW(key, name, 0, value.type, value.data.empty() ? nullptr : value.data.data(), static_cast<DWORD>(value.data.size())) == ERROR_SUCCESS;
}

bool WriteHidden(HKEY key, const wchar_t* name)
{
    const DWORD one = 1;
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one)) == ERROR_SUCCESS;
}

// Puts one subkey back to its recorded values. A key that was created by the hide is removed once
// its values are gone; a key that existed is recreated if something else deleted it meanwhile.
bool RestoreKey(const std::wstring& path, bool keyExisted, bool classic, const std::vector<IconState>& icons, bool& anyChange)
{
    RegKey key;
    bool currentlyExists = false;
    if (!OpenExisting(path, KEY_QUERY_VALUE | KEY_SET_VALUE, key, currentlyExists))
        return false;
    const auto& defs = SystemIcons();
    if (!keyExisted) {
        if (!currentlyExists)
            return true;
        for (size_t i = 0; i < defs.size(); ++i) {
            RegistryValue current;
            if (!QueryValue(key.Get(), defs[i].clsid, current))
                return false;
            if (current.present) {
                if (!DeleteValue(key.Get(), defs[i].clsid))
                    return false;
                anyChange = true;
            }
        }
        key.Reset();
        const LSTATUS removed = RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
        if (removed != ERROR_SUCCESS && removed != ERROR_FILE_NOT_FOUND)
            Log(L"desktop system icons: kept non-empty key %s (%ld)", path.c_str(), long(removed));
        return true;
    }
    if (!currentlyExists) {
        const LSTATUS created =
            RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, key.Put(), nullptr);
        if (created != ERROR_SUCCESS)
            return false;
        anyChange = true;
    }
    for (size_t i = 0; i < defs.size(); ++i) {
        const RegistryValue& wanted = classic ? icons[i].classicStartPanel : icons[i].newStartPanel;
        RegistryValue current;
        if (!QueryValue(key.Get(), defs[i].clsid, current))
            return false;
        if (SameValue(current, wanted))
            continue;
        if (!WriteValue(key.Get(), defs[i].clsid, wanted))
            return false;
        anyChange = true;
    }
    return true;
}

} // namespace

const std::vector<SystemIcon>& SystemIcons()
{
    static const std::vector<SystemIcon> icons(std::begin(kSystemIcons), std::end(kSystemIcons));
    return icons;
}

bool IsHiddenValue(const RegistryValue& value)
{
    return value.present && value.type == REG_DWORD && value.data.size() == sizeof(DWORD) && value.dword == 1;
}

bool ReadSnapshot(const std::wstring& subKey, Snapshot& snapshot)
{
    snapshot = {};
    snapshot.subKey = subKey.empty() ? std::wstring(kHideDesktopIconsKey) : subKey;
    const auto& defs = SystemIcons();
    snapshot.icons.resize(defs.size());
    for (size_t i = 0; i < defs.size(); ++i)
        snapshot.icons[i].clsid = defs[i].clsid;

    const std::wstring newPath = JoinPath(snapshot.subKey, kNewStartPanel);
    RegKey newKey;
    if (!OpenExisting(newPath, KEY_QUERY_VALUE, newKey, snapshot.newStartPanelKeyExisted))
        return false;
    if (snapshot.newStartPanelKeyExisted) {
        for (size_t i = 0; i < defs.size(); ++i)
            if (!QueryValue(newKey.Get(), defs[i].clsid, snapshot.icons[i].newStartPanel))
                return false;
    }

    const std::wstring classicPath = JoinPath(snapshot.subKey, kClassicStartPanel);
    RegKey classicKey;
    if (!OpenExisting(classicPath, KEY_QUERY_VALUE, classicKey, snapshot.classicStartPanelKeyExisted))
        return false;
    if (snapshot.classicStartPanelKeyExisted) {
        for (size_t i = 0; i < defs.size(); ++i)
            if (!QueryValue(classicKey.Get(), defs[i].clsid, snapshot.icons[i].classicStartPanel))
                return false;
    }
    return true;
}

HideResult HideSystemIcons(const Target& target)
{
    HideResult result;
    if (!ReadSnapshot(target.subKey, result.snapshot)) {
        Log(L"desktop system icons: could not read the current values");
        return result;
    }
    const Snapshot& before = result.snapshot;
    const auto& defs = SystemIcons();
    const bool classicExists = before.classicStartPanelKeyExisted;
    std::vector<bool> needNew(defs.size(), false);
    std::vector<bool> needClassic(defs.size(), false);
    size_t hiddenCount = 0;
    size_t alreadyCount = 0;
    bool anyNew = false;
    bool anyClassic = false;
    for (size_t i = 0; i < defs.size(); ++i) {
        const IconState& icon = before.icons[i];
        needNew[i] = !before.newStartPanelKeyExisted || !IsHiddenValue(icon.newStartPanel);
        needClassic[i] = classicExists && !IsHiddenValue(icon.classicStartPanel);
        anyNew = anyNew || needNew[i];
        anyClassic = anyClassic || needClassic[i];
        if (needNew[i] || needClassic[i])
            ++hiddenCount;
        else
            ++alreadyCount;
    }
    if (!anyNew && !anyClassic) {
        result.succeeded = true;
        result.verified = true;
        result.alreadyHidden = alreadyCount;
        return result;
    }

    const auto rollback = [&] {
        if (!RestoreSystemIcons(before, false))
            Log(L"desktop system icons: rollback could not restore the previous values");
    };

    const std::wstring newPath = JoinPath(before.subKey, kNewStartPanel);
    RegKey newKey;
    if (anyNew) {
        const LSTATUS status =
            RegCreateKeyExW(HKEY_CURRENT_USER, newPath.c_str(), 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, newKey.Put(), nullptr);
        if (status != ERROR_SUCCESS) {
            Log(L"desktop system icons: could not open NewStartPanel (0x%08lX)", static_cast<unsigned long>(status));
            rollback();
            return result;
        }
    }
    const std::wstring classicPath = JoinPath(before.subKey, kClassicStartPanel);
    RegKey classicKey;
    if (anyClassic) {
        const LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, classicPath.c_str(), 0, KEY_QUERY_VALUE | KEY_SET_VALUE, classicKey.Put());
        if (status != ERROR_SUCCESS) {
            Log(L"desktop system icons: could not open ClassicStartPanel (0x%08lX)", static_cast<unsigned long>(status));
            rollback();
            return result;
        }
    }

    bool written = true;
    for (size_t i = 0; i < defs.size() && written; ++i) {
        if (needNew[i])
            written = WriteHidden(newKey.Get(), defs[i].clsid);
        if (written && needClassic[i])
            written = WriteHidden(classicKey.Get(), defs[i].clsid);
    }
    if (!written) {
        Log(L"desktop system icons: writing the hidden values failed; rolling back");
        rollback();
        if (target.refreshShell)
            SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        return result;
    }

    if (target.refreshShell) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        result.shellRefreshed = true;
    }

    // Reading the values back confirms Explorer will see every icon as hidden; the desktop itself is
    // verified by the caller's UI check.
    Snapshot after;
    bool allHidden = ReadSnapshot(before.subKey, after);
    for (size_t i = 0; allHidden && i < defs.size(); ++i) {
        if (!IsHiddenValue(after.icons[i].newStartPanel) || (classicExists && !IsHiddenValue(after.icons[i].classicStartPanel)))
            allHidden = false;
    }
    if (!allHidden) {
        Log(L"desktop system icons: read-back verification failed; rolling back");
        rollback();
        if (result.shellRefreshed) {
            SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
            result.shellRefreshed = false;
        }
        return result;
    }

    result.succeeded = true;
    result.changed = true;
    result.hidden = hiddenCount;
    result.alreadyHidden = alreadyCount;
    result.verified = true;
    Log(L"desktop system icons: hidden %zu (already hidden %zu)", hiddenCount, alreadyCount);
    return result;
}

bool RestoreSystemIcons(const Snapshot& snapshot, bool refreshShell)
{
    const auto& defs = SystemIcons();
    if (snapshot.icons.size() != defs.size())
        return false;
    const std::wstring base = snapshot.subKey.empty() ? std::wstring(kHideDesktopIconsKey) : snapshot.subKey;
    bool anyChange = false;
    const std::wstring newPath = JoinPath(base, kNewStartPanel);
    if (!RestoreKey(newPath, snapshot.newStartPanelKeyExisted, false, snapshot.icons, anyChange))
        return false;
    if (snapshot.classicStartPanelKeyExisted) {
        const std::wstring classicPath = JoinPath(base, kClassicStartPanel);
        if (!RestoreKey(classicPath, true, true, snapshot.icons, anyChange))
            return false;
    }

    Snapshot current;
    if (!ReadSnapshot(base, current))
        return false;
    for (size_t i = 0; i < defs.size(); ++i) {
        if (!SameValue(current.icons[i].newStartPanel, snapshot.icons[i].newStartPanel))
            return false;
        if (snapshot.classicStartPanelKeyExisted && !SameValue(current.icons[i].classicStartPanel, snapshot.icons[i].classicStartPanel))
            return false;
    }
    if (anyChange && refreshShell)
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    Log(L"desktop system icons: restored the previous values");
    return true;
}

} // namespace atrium::desktop_system_icons

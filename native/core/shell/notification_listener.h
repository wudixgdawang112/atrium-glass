// Windows notifications as Atrium cards, through UserNotificationListener
// (on by default since v0.6, D24). Unpackaged processes cannot subscribe to its
// NotificationChanged event, so a worker thread watches WPN's database
// directory for changes and only polls on change (plus a low-frequency fallback),
// avoiding the continuous 1 Hz GetNotificationsAsync polling that triggers WpnUserService
// database writes on Windows 11. The first read only records what is already there.
// While access is unavailable, it posts one card telling the user to allow notification
// access in Windows privacy settings and rechecks at a backing-off interval (30 s up to
// 5 min) instead of polling every 30 seconds forever. It never dismisses or changes
// anything in Windows, so the system banners still appear unless the user turns an app's
// banners off in Windows (keeping it in the notification centre).
#pragma once

#include "localization.h"
#include "notice.h"
#include "shell/toast_activation.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace atrium {

inline constexpr DWORD kWpnDebounceMs = 200;
inline constexpr ULONGLONG kWpnSelfEchoMs = 2000;
inline constexpr ULONGLONG kWpnIdleFallbackMs = 300000;
inline constexpr ULONGLONG kWpnRecentFallbackMs = 60000;
inline constexpr ULONGLONG kWpnNoWatchPollMs = 15000;
inline constexpr ULONGLONG kWpnShmCheckMs = 1000;
inline constexpr ULONGLONG kWpnDeniedRetryMs = 30000;
inline constexpr ULONGLONG kWpnDeniedRetryMaxMs = 300000;
inline constexpr ULONGLONG kWpnWatchRetryMs = 60000;

// Access does not change on its own between windows: back off from 30 s to the same
// 5-minute idle cadence used for the WPN fallback so a denial does not wake the
// worker every 30 seconds indefinitely.
inline ULONGLONG WpnAccessRetryMs(int deniedChecks)
{
    if (deniedChecks <= 0)
        return kWpnDeniedRetryMs;
    const unsigned shift = unsigned(std::min(deniedChecks, 4));
    return std::min<ULONGLONG>(kWpnDeniedRetryMs << shift, kWpnDeniedRetryMaxMs);
}

// One user-visible card per blocked-access episode; granting access resets it so a
// later revocation is announced again.
struct WpnAccessNoticeGate {
    bool announced = false;
    bool OnAccess(bool allowed)
    {
        if (allowed) {
            announced = false;
            return false;
        }
        if (announced)
            return false;
        announced = true;
        return true;
    }
};

// The card uses existing localized strings (new keys would be missing from the
// shipped locales) and opens Windows' notification privacy page.
inline Notice BuildNotificationAccessNotice()
{
    Notice notice;
    notice.source = L"atrium";
    notice.app = L"Atrium Glass";
    notice.unread = false;
    notice.countUnread = false;
    notice.title = Tr(L"Windows notifications");
    notice.body = Tr(L"Apps that send Windows notifications. Allow notification access in Windows privacy settings.");
    notice.action = L"uri:ms-settings:privacy-notifications";
    return notice;
}

inline bool IsWpnDatabaseFile(std::wstring_view fileName)
{
    const size_t slash = fileName.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos)
        fileName.remove_prefix(slash + 1);
    auto equalsAsciiNoCase = [](std::wstring_view a, std::wstring_view b) {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i) {
            const wchar_t ca = (a[i] >= L'A' && a[i] <= L'Z') ? wchar_t(a[i] + (L'a' - L'A')) : a[i];
            if (ca != b[i])
                return false;
        }
        return true;
    };
    return equalsAsciiNoCase(fileName, L"wpndatabase.db") || equalsAsciiNoCase(fileName, L"wpndatabase.db-wal") ||
           equalsAsciiNoCase(fileName, L"wpndatabase.db-journal");
}

// A read that failed (the notification platform unavailable, #295) is tried again after a second, doubling
// up to a minute, not at once over and over; logged the first few times in a row, then every hundredth.
inline ULONGLONG WpnFailureBackoffMs(int failures) { return failures <= 0 ? 0 : std::min<ULONGLONG>(1000ULL << std::min(failures - 1, 6), 60000); }
inline bool ShouldLogWpnFailure(int failures) { return failures <= 3 || failures % 100 == 0; }

struct WpnToastSignature {
    uint64_t hash = 0;
    int count = 0;
    bool operator==(const WpnToastSignature&) const = default;
};

// Read-only fingerprint of toast rows in wpndatabase.db; returns nullopt if unavailable, locked, or schema differs.
std::optional<WpnToastSignature> ReadWpnToastSignature(const std::wstring& dbPath);

// Copy of the 48-byte SQLite WAL-index header (bytes 0..47 of wpndatabase.db-shm when hdr1 == hdr2).
// WpnUserService keeps wpndatabase.db-wal open and reuses WAL frames in place without changing file size
// or directory LastWriteTime, so ReadDirectoryChangesW can stay silent; checking this 96-byte header
// catches every WAL commit in microseconds with zero disk writes or WpnUserService IPC.
struct WpnShmStamp {
    std::array<uint8_t, 48> header{};
    bool operator==(const WpnShmStamp&) const = default;
};

std::optional<WpnShmStamp> ReadWpnShmStamp(const std::wstring& shmPath);

// A second toast can arrive during the listener's own writes. Check once when the quiet period ends.
inline ULONGLONG WpnChangeDeadline(ULONGLONG now, ULONGLONG suppressUntil, ULONGLONG pending)
{
    return pending ? pending : std::max(now + kWpnDebounceMs, suppressUntil);
}

inline DWORD NextWpnWaitMs(ULONGLONG nowTick, bool watchActive, bool hasPendingDirPoll, ULONGLONG pendingPollAt, ULONGLONG lastPollAt, bool hasActiveToast)
{
    if (hasPendingDirPoll)
        return pendingPollAt > nowTick ? DWORD(std::min<ULONGLONG>(pendingPollAt - nowTick, INFINITE - 1)) : 0;
    const ULONGLONG fallback = !watchActive ? kWpnNoWatchPollMs : (hasActiveToast ? kWpnRecentFallbackMs : kWpnIdleFallbackMs);
    const ULONGLONG due = lastPollAt + fallback;
    return due > nowTick ? DWORD(std::min<ULONGLONG>(due - nowTick, INFINITE - 1)) : 0;
}

struct SeenToast {
    size_t hash = 0;
    bool posted = false;
    std::wstring app;
    std::wstring appId;
};

// Withdrawals for posted toasts absent from `now`, skipped on `first` or under `notifyAlways` unless in front.
std::vector<Notice> DiffGoneToasts(const std::map<uint32_t, SeenToast>& seen, const std::map<uint32_t, SeenToast>& now, bool first, bool notifyAlways,
                                   const std::function<bool(const SeenToast&)>& senderInFront);

class NotificationListener {
public:
    // Posts `msg` to `notify` with a heap-allocated Notice* in lParam (the receiver deletes it).
    NotificationListener(HWND notify, UINT msg, UINT accessMsg, UINT activatedMsg);
    ~NotificationListener();
    NotificationListener(const NotificationListener&) = delete;
    NotificationListener& operator=(const NotificationListener&) = delete;
    void SetAlways(bool on) { always_.store(on, std::memory_order_relaxed); }
    bool Activate(const Notice& notice);
    bool AccessAllowed() const { return accessAllowed_.load(std::memory_order_acquire); }

private:
    void Run();
    HWND notify_;
    UINT msg_;
    UINT accessMsg_;
    UINT activatedMsg_;
    std::mutex clicksMutex_;
    std::vector<ToastClick> clicks_;
    std::atomic<bool> accessAllowed_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> always_{false};
    HANDLE wake_ = nullptr;
    std::thread thread_;
};

} // namespace atrium

// Hosted tray send safety and the trust level of heuristic read-back matches.
#include "notice_actions.h"
#include "shell/tray_host.h"
#include "shell/tray_match.h"
#include "shell/tray_model.h"

#include <gtest/gtest.h>

#include <windows.h>

#include <string>

using namespace atrium;

namespace {

TEST(TrayHardeningTest, HostSendTargetChecksWindowReuse)
{
    using atrium::HostSendTarget;
    EXPECT_EQ(ClassifyHostSendTarget(true, true, 42, 42), HostSendTarget::Ok);
    EXPECT_EQ(ClassifyHostSendTarget(true, true, 0, 99), HostSendTarget::Ok) << "from an unknown owner pid reuse cannot be proven";
    EXPECT_EQ(ClassifyHostSendTarget(true, false, 42, 0), HostSendTarget::WindowGone);
    EXPECT_EQ(ClassifyHostSendTarget(true, true, 42, 43), HostSendTarget::WindowReused)
        << "a recycled HWND now belongs to another process and must not get the app's private callback";
    EXPECT_EQ(ClassifyHostSendTarget(false, true, 42, 42), HostSendTarget::NoCallback);
    EXPECT_STREQ(HostSendTargetName(HostSendTarget::WindowReused), L"the window handle now belongs to another process");
    EXPECT_STREQ(HostSendTargetName(HostSendTarget::WindowGone), L"the icon window is gone");
    EXPECT_STREQ(HostSendTargetName(HostSendTarget::NoCallback), L"the app takes no clicks");
    EXPECT_STREQ(HostSendTargetName(HostSendTarget::Ok), L"ok");
}

TEST(TrayHardeningTest, HostSendStatusAndUipiClassification)
{
    EXPECT_EQ(HostSendStatusForCounts(0, 3), HostSendStatus::NotSent);
    EXPECT_EQ(HostSendStatusForCounts(1, 3), HostSendStatus::Partial);
    EXPECT_EQ(HostSendStatusForCounts(3, 3), HostSendStatus::Sent);
    EXPECT_TRUE(HostSendRefusedByUipi(ERROR_ACCESS_DENIED, false)) << "access denied is classified as UIPI";
    EXPECT_TRUE(HostSendRefusedByUipi(0, true)) << "higher-integrity target needs no error code";
    EXPECT_FALSE(HostSendRefusedByUipi(ERROR_INVALID_WINDOW_HANDLE, false));
}

TEST(TrayHardeningTest, HeuristicMatchExeIsUntrustedForCrossFeatureActions)
{
    EXPECT_TRUE(tray_detail::MatchExeTrusted(tray::Method::Geometry));
    EXPECT_TRUE(tray_detail::MatchExeTrusted(tray::Method::Name));
    EXPECT_TRUE(tray_detail::MatchExeTrusted(tray::Method::Record));
    EXPECT_FALSE(tray_detail::MatchExeTrusted(tray::Method::Order)) << "order is positional evidence, not identity";
    EXPECT_FALSE(tray_detail::MatchExeTrusted(tray::Method::Running)) << "running program match is name-only evidence";
    EXPECT_FALSE(tray_detail::MatchExeTrusted(tray::Method::Unknown));

    Notice notice;
    notice.source = L"windows";
    notice.app = L"Steam";
    notice.appId = L"Steam";

    TrayIcon heuristic;
    heuristic.exe = L"c:\\steam\\steam.exe";
    heuristic.tip = L"Syncing save files";
    heuristic.trustedIdentity = tray_detail::MatchExeTrusted(tray::Method::Order);
    EXPECT_FALSE(TrayIconMatchesNotice(heuristic, notice)) << "an order-matched exe cannot redirect a notice click";
    heuristic.tip = L"Steam - syncing";
    EXPECT_TRUE(TrayIconMatchesNotice(heuristic, notice)) << "an explicit matching tooltip still identifies the icon";

    TrayIcon named;
    named.exe = L"c:\\steam\\steam.exe";
    named.tip = L"Steam";
    named.trustedIdentity = tray_detail::MatchExeTrusted(tray::Method::Name);
    EXPECT_TRUE(TrayIconMatchesNotice(named, notice)) << "a name-matched exe still matches its own notices";
}

} // namespace

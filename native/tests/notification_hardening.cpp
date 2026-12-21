// Notification listener access degradation helpers: retry cadence and the privacy-settings card.
#include "shell/notification_listener.h"

#include <gtest/gtest.h>

#include <string>

using namespace atrium;

namespace {

TEST(NotificationHardeningTest, AccessRetryBacksOffAndStopsThirtySecondPolling)
{
    EXPECT_EQ(WpnAccessRetryMs(-1), 30000u);
    EXPECT_EQ(WpnAccessRetryMs(0), 30000u);
    EXPECT_EQ(WpnAccessRetryMs(1), 60000u);
    EXPECT_EQ(WpnAccessRetryMs(2), 120000u);
    EXPECT_EQ(WpnAccessRetryMs(3), 240000u);
    EXPECT_EQ(WpnAccessRetryMs(4), 300000u);
    EXPECT_EQ(WpnAccessRetryMs(100), kWpnDeniedRetryMaxMs);
    EXPECT_EQ(kWpnDeniedRetryMaxMs, 300000u);
}

TEST(NotificationHardeningTest, AccessNoticeIsAnnouncedOncePerBlockedEpisode)
{
    WpnAccessNoticeGate gate;
    EXPECT_TRUE(gate.OnAccess(false)) << "first blocked observation posts the card";
    EXPECT_FALSE(gate.OnAccess(false)) << "later retries do not repeat the card";
    EXPECT_FALSE(gate.OnAccess(true));
    EXPECT_TRUE(gate.OnAccess(false)) << "a later revocation is announced again";
    EXPECT_FALSE(gate.OnAccess(false));
}

TEST(NotificationHardeningTest, AccessNoticePointsToWindowsPrivacySettings)
{
    const Notice notice = BuildNotificationAccessNotice();
    EXPECT_EQ(notice.source, L"atrium");
    EXPECT_EQ(notice.app, L"Atrium Glass");
    EXPECT_FALSE(notice.unread) << "status card must not ring the bell";
    EXPECT_FALSE(notice.countUnread);
    EXPECT_EQ(notice.title, std::wstring(Tr(L"Windows notifications")));
    EXPECT_EQ(notice.body, std::wstring(Tr(L"Apps that send Windows notifications. Allow notification access in Windows privacy settings.")));
    EXPECT_EQ(notice.action, L"uri:ms-settings:privacy-notifications");
}

} // namespace

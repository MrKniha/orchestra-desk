#include <gtest/gtest.h>

#include "od/core/events/ActivityEvent.hpp"

using namespace od::core::events;

TEST(ActivityEvent, TypeStringsRoundTrip) {
  for (int i = 0; i <= static_cast<int>(EventType::ModelReasoned); ++i) {
    const auto type = static_cast<EventType>(i);
    const auto text = toString(type);
    ASSERT_NE(text, "unknown");
    EXPECT_EQ(eventTypeFromString(text), type);
  }
}

TEST(ActivityEvent, StatusAndTrustRoundTrip) {
  for (int i = 0; i <= static_cast<int>(EventStatus::AwaitingApproval); ++i) {
    const auto s = static_cast<EventStatus>(i);
    EXPECT_EQ(eventStatusFromString(toString(s)), s);
  }
  EXPECT_EQ(trustLevelFromString("untrusted"), TrustLevel::Untrusted);
  EXPECT_FALSE(eventTypeFromString("bogus").has_value());
}

TEST(ActivityEvent, DefaultsAreSafe) {
  const ActivityEvent e;
  EXPECT_EQ(e.status, EventStatus::Pending);
  EXPECT_EQ(e.trustLevel, TrustLevel::Trusted);
  EXPECT_FALSE(e.agentId.has_value());
}

#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "od/core/util/Uuid.hpp"

using od::core::util::isUuidV7;
using od::core::util::ManualClock;
using od::core::util::UuidV7Generator;

TEST(UuidV7, FormatVersionAndVariant) {
  const ManualClock clock;
  UuidV7Generator gen(clock, 42);
  const auto id = gen.next();
  EXPECT_TRUE(isUuidV7(id)) << id;
  EXPECT_FALSE(isUuidV7("00000000-0000-4000-8000-000000000000"));
  EXPECT_FALSE(isUuidV7("not-a-uuid"));
}

TEST(UuidV7, StrictlyIncreasingWithinOneMillisecond) {
  const ManualClock clock;  // time never moves: forces counter (and overflow) path
  UuidV7Generator gen(clock, 7);
  std::vector<std::string> ids;
  for (int i = 0; i < 10000; ++i) {
    ids.push_back(gen.next());
  }
  for (std::size_t i = 1; i < ids.size(); ++i) {
    ASSERT_LT(ids[i - 1], ids[i]) << i;
  }
  EXPECT_EQ(std::set<std::string>(ids.begin(), ids.end()).size(), ids.size());
}

TEST(UuidV7, ClockGoingBackKeepsOrder) {
  ManualClock clock;
  UuidV7Generator gen(clock, 1);
  clock.advanceUs(5'000);
  const auto a = gen.next();
  clock.advanceUs(-3'000);
  const auto b = gen.next();
  EXPECT_LT(a, b);
}

TEST(UuidV7, DeterministicForSameSeedAndClock) {
  const ManualClock c1;
  const ManualClock c2;
  UuidV7Generator g1(c1, 99);
  UuidV7Generator g2(c2, 99);
  EXPECT_EQ(g1.next(), g2.next());
}

/**
 * @file tests/unit/test_denbar_protocol.cpp
 * @brief Exercise malformed protocol fields and independently bounded bitrate budgets.
 */
// test includes
#include "../tests_common.h"

// local includes
#include "src/denbar/protocol.h"

TEST(DenbarProtocol, DecimalFieldsRejectGarbageSignsAndOverflow) {
  EXPECT_EQ(*denbar::protocol_integer("0"), 0);
  EXPECT_EQ(*denbar::protocol_integer("2147483647"), 2147483647);
  for (const auto text : {"", "-1", "+1", " 1", "1 ", "1junk", "2147483648", "99999999999999999999", "0x10"}) {
    EXPECT_FALSE(denbar::protocol_integer(text)) << text;
  }
}

TEST(DenbarProtocol, ExplicitLaunchModeCannotMasqueradeAsAbsentFields) {
  const auto parsed = denbar::parse_launch_mode("3840x2160x300");
  ASSERT_TRUE(parsed);
  EXPECT_EQ(*parsed, (std::array<int, 3> {3840, 2160, 300}));
  for (const auto text : {"", "0x0x0", "1920x0x60", "1920x1080", "1920x1080x60x1", "-1x1080x60", "1920junkx1080x60", "999999999999x1080x60"}) {
    EXPECT_FALSE(denbar::parse_launch_mode(text)) << text;
  }
}

TEST(DenbarProtocol, EachClientBudgetMustMatchTheSameEnabledMediaTuple) {
  denbar::profile_t profile;
  profile.allow_experimental = true;
  profile.allowed_modes.push_back({"hevc", 1920, 1080, 60, 20000, "Experimental", ""});
  denbar::mode_request_t request {"hevc", 1920, 1080, 60, 16000};
  EXPECT_TRUE(denbar::validate_announce(profile, request, 20000, 0, 0, 2));
  EXPECT_TRUE(denbar::validate_announce(profile, request, 0, 0, 0, 6));
  EXPECT_TRUE(denbar::validate_announce(profile, request, 0, 0, 0, 8));
  EXPECT_FALSE(denbar::validate_announce(profile, request, 20001, 0, 0, 2));
  EXPECT_FALSE(denbar::validate_announce(profile, request, -1, 0, 0, 2));
  EXPECT_FALSE(denbar::validate_announce(profile, request, 20000, 1, 0, 2));
  EXPECT_FALSE(denbar::validate_announce(profile, request, 20000, 0, 1, 2));
  EXPECT_FALSE(denbar::validate_announce(profile, request, 20000, 0, 0, 3));
  request.bitrate_kbps = 20001;
  EXPECT_FALSE(denbar::validate_announce(profile, request, 1000, 0, 0, 2));
  request.bitrate_kbps = 0;
  EXPECT_FALSE(denbar::validate_announce(profile, request, 20000, 0, 0, 2));
  request.bitrate_kbps = 16000;
  request.fps = 120;
  EXPECT_FALSE(denbar::validate_announce(profile, request, 20000, 0, 0, 2));
  request.fps = 60;
  profile.allow_experimental = false;
  EXPECT_FALSE(denbar::validate_announce(profile, request, 20000, 0, 0, 2));
}

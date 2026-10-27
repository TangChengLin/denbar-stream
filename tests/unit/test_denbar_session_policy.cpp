/**
 * @file tests/unit/test_denbar_session_policy.cpp
 * @brief Exercise competing sessions, configuration exclusion, expiry and shared lease lifetime.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <atomic>
#include <barrier>
#include <thread>
#include <vector>

// local includes
#include <src/denbar/session_policy.h>

TEST(DenbarSessionPolicy, ExactlyOneConcurrentReservationWins) {
  denbar::admission_gate gate;
  std::barrier start(16);
  std::atomic<int> successes {};
  std::vector<std::jthread> threads;
  for (int i = 0; i < 16; ++i) {
    threads.emplace_back([&]() {
      start.arrive_and_wait();
      if (gate.reserve("paired-client")) {
        ++successes;
      }
    });
  }
  threads.clear();
  EXPECT_EQ(successes, 1);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::reserved);
}

TEST(DenbarSessionPolicy, ConfigurationAndEveryTransportStateExcludeEachOther) {
  denbar::admission_gate gate;
  EXPECT_FALSE(gate.reserve(""));
  const auto token = gate.reserve("client");
  ASSERT_TRUE(token);
  EXPECT_FALSE(gate.begin_config_update());
  EXPECT_TRUE(gate.activate(*token));
  EXPECT_FALSE(gate.activate(*token));
  EXPECT_FALSE(gate.begin_config_update());
  EXPECT_FALSE(gate.reserve("other-client"));
  gate.end_config_update(*token);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::active);
  gate.release(*token);
  const auto config = gate.begin_config_update();
  ASSERT_TRUE(config);
  EXPECT_GT(*config, *token);
  EXPECT_FALSE(gate.reserve("client"));
  EXPECT_FALSE(gate.begin_config_update());
  EXPECT_FALSE(gate.activate(*config));
  gate.release(*config);
  gate.end_config_update(*token);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::configuring);
  gate.end_config_update(*config);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
}

TEST(DenbarSessionPolicy, OldReleaseAndExpiryCannotAffectNewGeneration) {
  denbar::admission_gate gate;
  const auto old = gate.reserve("old");
  ASSERT_TRUE(old);
  EXPECT_TRUE(gate.expire_reserved(*old));
  const auto current = gate.reserve("new");
  ASSERT_TRUE(current);
  EXPECT_GT(*current, *old);
  gate.release(*old);
  EXPECT_FALSE(gate.expire_reserved(*old));
  EXPECT_FALSE(gate.activate(*old));
  EXPECT_TRUE(gate.activate(*current));
  EXPECT_FALSE(gate.expire_reserved(*current));
  EXPECT_FALSE(gate.reserve("third"));
  gate.release(*current);
  gate.release(*current);
  EXPECT_TRUE(gate.reserve("retry"));
}

TEST(DenbarSessionPolicy, SharedTransportLifetimeAndFailureReleaseAreGenerationSafe) {
  denbar::admission_gate gate;
  auto token = gate.reserve("client");
  ASSERT_TRUE(token);
  auto pending = std::make_shared<denbar::admission_lease>(gate, *token);
  auto transport = pending;
  EXPECT_EQ(pending->token(), *token);
  EXPECT_TRUE(transport->activate());
  pending.reset();
  EXPECT_FALSE(gate.reserve("other"));
  transport.reset();
  token = gate.reserve("retry");
  ASSERT_TRUE(token);
  auto failed = std::make_shared<denbar::admission_lease>(gate, *token);
  failed->release();
  const auto next = gate.reserve("new");
  ASSERT_TRUE(next);
  failed.reset();
  EXPECT_EQ(gate.state(), denbar::admission_state_e::reserved);
  EXPECT_TRUE(gate.activate(*next));
}

TEST(DenbarSessionPolicy, CancelInvalidatesEveryTransportGenerationBeforeCleanup) {
  denbar::admission_gate gate;
  for (const auto active : {false, true}) {
    const auto old = gate.reserve("client");
    ASSERT_TRUE(old);
    if (active) {
      ASSERT_TRUE(gate.activate(*old));
    }
    const auto stop = gate.begin_cancel();
    ASSERT_TRUE(stop);
    EXPECT_FALSE(gate.activate(*old));
    gate.release(*old);
    EXPECT_FALSE(gate.expire_reserved(*old));
    EXPECT_FALSE(gate.reserve("racing-launch"));
    EXPECT_FALSE(gate.begin_config_update());
    EXPECT_FALSE(gate.begin_cancel());
    gate.end_config_update(*stop);
    EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
  }
  const auto idle_stop = gate.begin_cancel();
  ASSERT_TRUE(idle_stop);
  gate.end_config_update(*idle_stop);
}

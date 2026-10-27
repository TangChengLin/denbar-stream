/**
 * @file tests/unit/test_denbar_listener.cpp
 * @brief Exercise actual asynchronous callback failures at the listener thread boundary.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <stdexcept>
#include <thread>

// lib includes
#include <boost/asio.hpp>

// local includes
#include "src/denbar/listener.h"

TEST(DenbarListener, ExceptionsAndUnexpectedReturnAlwaysNotifyShutdown) {
  for (int scenario = 0; scenario < 4; ++scenario) {
    boost::asio::io_context io;
    boost::asio::post(io, [scenario] {
      if (scenario == 0) {
        throw std::runtime_error("listener failed");
      }
      if (scenario == 1 || scenario == 3) {
        throw 42;
      }
    });
    int failures = 0;
    int shutdowns = 0;
    std::jthread worker([&] {
      denbar::guard_listener([&] {
        io.run();
      },
                             [] {
                               return false;
                             },
                             [&] {
                               ++failures;
                               if (scenario == 3) {
                                 throw std::runtime_error("rollback reporter failed");
                               }
                             },
                             [&] {
                               ++shutdowns;
                             });
    });
    worker.join();
    EXPECT_EQ(failures, 1) << scenario;
    EXPECT_EQ(shutdowns, 1) << scenario;
  }
}

TEST(DenbarListener, NormalShutdownDoesNotInventAStartupFailure) {
  int calls = 0;
  int failures = 0;
  denbar::guard_listener([&] {
    ++calls;
  },
                         [] {
                           return true;
                         },
                         [&] {
                           ++failures;
                         },
                         [&] {
                           ++failures;
                         });
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(failures, 0);
}

TEST(DenbarListener, BrokenShutdownProbeAndNotificationRemainContainedAtThreadBoundary) {
  int failures = 0;
  int notifications = 0;
  EXPECT_NO_THROW(denbar::guard_listener([] {
  },
                                         []() -> bool {
                                           throw std::runtime_error("probe failed");
                                         },
                                         [&] {
                                           ++failures;
                                         },
                                         [&] {
                                           ++notifications;
                                           throw std::runtime_error("notification failed");
                                         }));
  EXPECT_EQ(failures, 1);
  EXPECT_EQ(notifications, 1);
}

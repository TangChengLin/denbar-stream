/**
 * @file tests/unit/test_denbar_stream_metrics.cpp
 * @brief Deterministic per-session stream counters and elapsed-window regressions.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <chrono>
#include <limits>
#include <stop_token>

// local includes
#include <src/denbar/stream_metrics.h>

using namespace std::chrono_literals;

namespace {
  /**
   * @brief Verify that absent stage samples remain unknown instead of inheriting another window.
   * @param window Completed frame observation window.
   */
  void expect_no_nvenc_stages(const denbar::frame_window_t &window) {
    EXPECT_EQ(window.nvenc_map_samples, 0u);
    EXPECT_FALSE(window.nvenc_map_average_ms);
    EXPECT_FALSE(window.nvenc_map_max_ms);
    EXPECT_EQ(window.nvenc_submit_samples, 0u);
    EXPECT_FALSE(window.nvenc_submit_average_ms);
    EXPECT_FALSE(window.nvenc_submit_max_ms);
    EXPECT_EQ(window.nvenc_wait_samples, 0u);
    EXPECT_FALSE(window.nvenc_wait_average_ms);
    EXPECT_FALSE(window.nvenc_wait_max_ms);
    EXPECT_EQ(window.nvenc_bitstream_samples, 0u);
    EXPECT_FALSE(window.nvenc_bitstream_average_ms);
    EXPECT_FALSE(window.nvenc_bitstream_max_ms);
  }
}  // namespace

/** @brief A successful full send remains observable after a reporter drains its own window. */
TEST(DenbarStreamMetrics, DeliveryEvidenceSeparatesTheControlChannelFromCompleteFrames) {
  denbar::stream_metrics_t metrics;
  metrics.record_send(true, false);
  EXPECT_EQ(metrics.delivery(), (std::pair {false, false}));
  metrics.start({});
  metrics.control_connected(true);
  metrics.record_send(false, false);
  EXPECT_EQ(metrics.delivery(), (std::pair {true, false}));
  metrics.record_send(true, false);
  ASSERT_TRUE(metrics.take_window(denbar::stream_metrics_t::clock::time_point {} + 10s));
  EXPECT_EQ(metrics.delivery(), (std::pair {true, true}));
  metrics.control_connected(false);
  EXPECT_EQ(metrics.delivery(), (std::pair {false, true}));
}

/** @brief An earlier ENet connection survives the video ping, while sends before capture cannot mark a first frame. */
TEST(DenbarStreamMetrics, ControlCanConnectBeforeVideoStarts) {
  denbar::stream_metrics_t metrics;
  metrics.control_connected(true);
  metrics.record_send(true, false);
  EXPECT_EQ(metrics.delivery(), (std::pair {true, false}));
  metrics.start({});
  EXPECT_EQ(metrics.delivery(), (std::pair {true, false}));
  metrics.record_send(true, false);
  EXPECT_EQ(metrics.delivery(), (std::pair {true, true}));
  metrics.control_connected(false);
  metrics.start({});
  EXPECT_EQ(metrics.delivery(), (std::pair {false, true}));
}

TEST(DenbarStreamMetrics, StartsOnlyAfterVideoPingAndReportsAtTenSeconds) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.record_capture(true);
  metrics.record_nvenc(1ms, true);
  metrics.record_send(true, false);
  EXPECT_FALSE(metrics.take_window(origin + 20s));

  metrics.start(origin);
  for (int frame = 0; frame < 1200; ++frame) {
    metrics.record_capture(true);
    metrics.record_nvenc(1ms, true);
    metrics.record_send(true, false);
  }
  EXPECT_FALSE(metrics.take_window(origin + 10s - 1ns));
  const auto window = metrics.take_window(origin + 10s);
  ASSERT_TRUE(window);
  EXPECT_EQ(window->elapsed, 10s);
  EXPECT_EQ(window->captured, 1200u);
  EXPECT_EQ(window->desktop_updated, 1200u);
  EXPECT_EQ(window->pointer_only, 0u);
  EXPECT_EQ(window->nvenc_samples, 1200u);
  EXPECT_EQ(window->sent, 1200u);
  EXPECT_DOUBLE_EQ(window->capture_fps, 120.0);
  EXPECT_DOUBLE_EQ(window->send_fps, 120.0);
  EXPECT_FALSE(metrics.take_window(origin + 10s));
}

TEST(DenbarStreamMetrics, UsesActualElapsedTimeAndStartsTheNextWindowAtItsSnapshot) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.start(origin);
  for (int frame = 0; frame < 1200; ++frame) {
    metrics.record_send(true, false);
  }
  const auto late = metrics.take_window(origin + 12s);
  ASSERT_TRUE(late);
  EXPECT_EQ(late->elapsed, 12s);
  EXPECT_DOUBLE_EQ(late->send_fps, 100.0);

  metrics.record_send(true, false);
  EXPECT_FALSE(metrics.take_window(origin + 22s - 1ns));
  const auto next = metrics.take_window(origin + 22s);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->sent, 1u);
  EXPECT_DOUBLE_EQ(next->send_fps, 0.1);
}

TEST(DenbarStreamMetrics, SeparatesDesktopPointerRepeatedAndFailedWork) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.start(origin);
  metrics.record_capture(true);
  metrics.record_capture(false);
  metrics.record_capture(false);
  metrics.record_nvenc(1ms, true);
  metrics.record_nvenc(2ms, true);
  metrics.record_nvenc(3ms, true);
  metrics.record_nvenc(100ms, false);
  metrics.record_send(true, false);
  metrics.record_send(true, true);
  metrics.record_send(false, false);
  metrics.record_send(false, true);

  const auto window = metrics.take_window(origin + 10s);
  ASSERT_TRUE(window);
  EXPECT_EQ(window->captured, 3u);
  EXPECT_EQ(window->desktop_updated, 1u);
  EXPECT_EQ(window->pointer_only, 2u);
  EXPECT_DOUBLE_EQ(window->capture_fps, 0.1);
  EXPECT_EQ(window->nvenc_samples, 3u);
  EXPECT_EQ(window->nvenc_failures, 1u);
  ASSERT_TRUE(window->nvenc_average_ms);
  ASSERT_TRUE(window->nvenc_max_ms);
  EXPECT_DOUBLE_EQ(*window->nvenc_average_ms, 2.0);
  EXPECT_DOUBLE_EQ(*window->nvenc_max_ms, 3.0);
  EXPECT_EQ(window->sent, 2u);
  EXPECT_EQ(window->send_failures, 2u);
  EXPECT_EQ(window->repeated, 1u);
  EXPECT_DOUBLE_EQ(window->send_fps, 0.2);
}

TEST(DenbarStreamMetrics, EmptyWindowsRemainObservableWithUnknownTiming) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.start(origin);
  const auto empty = metrics.take_window(origin + 10s);
  ASSERT_TRUE(empty);
  EXPECT_EQ(empty->captured, 0u);
  EXPECT_EQ(empty->nvenc_samples, 0u);
  EXPECT_EQ(empty->sent, 0u);
  EXPECT_DOUBLE_EQ(empty->capture_fps, 0.0);
  EXPECT_DOUBLE_EQ(empty->send_fps, 0.0);
  EXPECT_FALSE(empty->nvenc_average_ms);
  EXPECT_FALSE(empty->nvenc_max_ms);

  metrics.record_nvenc(0ns, true);
  const auto zero_duration = metrics.take_window(origin + 20s);
  ASSERT_TRUE(zero_duration);
  EXPECT_EQ(zero_duration->nvenc_samples, 1u);
  ASSERT_TRUE(zero_duration->nvenc_average_ms);
  EXPECT_DOUBLE_EQ(*zero_duration->nvenc_average_ms, 0.0);
}

TEST(DenbarStreamMetrics, RepeatedStartPreservesTheRunWhileNewInstancesStayIsolated) {
  denbar::stream_metrics_t first;
  denbar::stream_metrics_t second;
  const denbar::stream_metrics_t::clock::time_point origin {};
  first.start(origin);
  first.record_capture(true);
  first.record_nvenc(3ms, true);
  first.record_send(true, true);
  first.start(origin + 5s);
  second.start(origin + 5s);
  second.record_send(true, false);
  EXPECT_FALSE(second.take_window(origin + 10s));

  const auto first_window = first.take_window(origin + 10s);
  ASSERT_TRUE(first_window);
  EXPECT_EQ(first_window->captured, 1u);
  EXPECT_EQ(first_window->repeated, 1u);
  const auto second_window = second.take_window(origin + 15s);
  ASSERT_TRUE(second_window);
  EXPECT_EQ(second_window->captured, 0u);
  EXPECT_EQ(second_window->nvenc_samples, 0u);
  EXPECT_EQ(second_window->sent, 1u);
  EXPECT_EQ(second_window->repeated, 0u);
  EXPECT_FALSE(second_window->nvenc_average_ms);
}

TEST(DenbarStreamMetrics, RejectsClockRollbackWithoutLosingSamples) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.start(origin);
  metrics.record_send(true, false);
  EXPECT_FALSE(metrics.take_window(origin - 1s));
  const auto window = metrics.take_window(origin + 10s);
  ASSERT_TRUE(window);
  EXPECT_EQ(window->sent, 1u);
}

TEST(DenbarStreamMetrics, AlreadyStoppedReporterDoesNotWaitOrConsumeAWindow) {
  denbar::stream_metrics_t metrics;
  std::stop_source stop;
  stop.request_stop();
  metrics.report(stop.get_token(), "00000000000000000000000000000001");
  const auto origin = denbar::stream_metrics_t::clock::now() - 20s;
  metrics.start(origin);
  metrics.record_send(true, false);
  metrics.report(stop.get_token(), "00000000000000000000000000000001");
  const auto window = metrics.take_window(origin + 10s);
  ASSERT_TRUE(window);
  EXPECT_EQ(window->sent, 1u);
}

TEST(DenbarStreamMetrics, DdxAccumulatedFramesIncludeZeroAndKeepWideSums) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.start(origin);
  for (const std::uint32_t frames : {0u, 1u, 4u, 2u}) {
    metrics.record_ddx_acquired(frames);
  }
  const auto mixed = metrics.take_window(origin + 10s);
  ASSERT_TRUE(mixed);
  EXPECT_EQ(mixed->ddx_accumulated_frames, 7u);
  EXPECT_EQ(mixed->ddx_accumulated_max, 4u);
  EXPECT_EQ(mixed->ddx_accumulated_extra_frames, 4u);
  EXPECT_EQ(mixed->captured, 0u);

  metrics.record_ddx_acquired(0);
  const auto zero = metrics.take_window(origin + 20s);
  ASSERT_TRUE(zero);
  EXPECT_EQ(zero->ddx_accumulated_frames, 0u);
  EXPECT_EQ(zero->ddx_accumulated_max, 0u);
  EXPECT_EQ(zero->ddx_accumulated_extra_frames, 0u);

  constexpr auto maximum = std::numeric_limits<std::uint32_t>::max();
  metrics.record_ddx_acquired(maximum);
  metrics.record_ddx_acquired(maximum);
  const auto wide = metrics.take_window(origin + 30s);
  ASSERT_TRUE(wide);
  EXPECT_EQ(wide->ddx_accumulated_frames, std::uint64_t {maximum} * 2);
  EXPECT_EQ(wide->ddx_accumulated_max, maximum);
  EXPECT_EQ(wide->ddx_accumulated_extra_frames, (std::uint64_t {maximum} - 1) * 2);
}

TEST(DenbarStreamMetrics, DdxSeparatesPollWaitTimeoutsAndPacingMisses) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.start(origin);
  metrics.record_ddx_timeout(true);
  metrics.record_ddx_timeout(true);
  metrics.record_ddx_timeout(false);
  metrics.record_ddx_timeout(false);
  metrics.record_ddx_timeout(false);
  metrics.record_ddx_pacing_miss();
  metrics.record_ddx_pacing_miss();
  metrics.record_ddx_pacing_miss();
  metrics.record_ddx_pacing_miss();
  EXPECT_FALSE(metrics.take_window(origin + 10s - 1ns));
  const auto window = metrics.take_window(origin + 10s);
  ASSERT_TRUE(window);
  EXPECT_EQ(window->ddx_poll_timeouts, 2u);
  EXPECT_EQ(window->ddx_wait_timeouts, 3u);
  EXPECT_EQ(window->ddx_pacing_misses, 4u);
  EXPECT_EQ(window->ddx_accumulated_frames, 0u);
  EXPECT_EQ(window->ddx_accumulated_max, 0u);
  EXPECT_EQ(window->ddx_accumulated_extra_frames, 0u);
  EXPECT_EQ(window->captured, 0u);
  EXPECT_EQ(window->send_failures, 0u);
}

TEST(DenbarStreamMetrics, DdxIgnoresUnstartedEventsAndResetsWithoutCrossingSessions) {
  denbar::stream_metrics_t first;
  denbar::stream_metrics_t second;
  const denbar::stream_metrics_t::clock::time_point origin {};
  first.record_ddx_timeout(true);
  first.record_ddx_timeout(false);
  first.record_ddx_acquired(9);
  first.record_ddx_pacing_miss();
  first.start(origin);
  const auto unstarted = first.take_window(origin + 10s);
  ASSERT_TRUE(unstarted);
  EXPECT_EQ(unstarted->ddx_poll_timeouts, 0u);
  EXPECT_EQ(unstarted->ddx_wait_timeouts, 0u);
  EXPECT_EQ(unstarted->ddx_accumulated_frames, 0u);
  EXPECT_EQ(unstarted->ddx_accumulated_max, 0u);
  EXPECT_EQ(unstarted->ddx_accumulated_extra_frames, 0u);
  EXPECT_EQ(unstarted->ddx_pacing_misses, 0u);

  first.record_ddx_timeout(true);
  first.record_ddx_timeout(false);
  first.record_ddx_acquired(5);
  first.record_ddx_pacing_miss();
  first.start(origin + 15s);
  second.start(origin + 10s);
  second.record_ddx_timeout(false);
  second.record_ddx_timeout(false);
  second.record_ddx_acquired(1);
  const auto first_window = first.take_window(origin + 20s);
  const auto second_window = second.take_window(origin + 20s);
  ASSERT_TRUE(first_window);
  ASSERT_TRUE(second_window);
  EXPECT_EQ(first_window->ddx_poll_timeouts, 1u);
  EXPECT_EQ(first_window->ddx_wait_timeouts, 1u);
  EXPECT_EQ(first_window->ddx_accumulated_frames, 5u);
  EXPECT_EQ(first_window->ddx_accumulated_max, 5u);
  EXPECT_EQ(first_window->ddx_accumulated_extra_frames, 4u);
  EXPECT_EQ(first_window->ddx_pacing_misses, 1u);
  EXPECT_EQ(second_window->ddx_poll_timeouts, 0u);
  EXPECT_EQ(second_window->ddx_wait_timeouts, 2u);
  EXPECT_EQ(second_window->ddx_accumulated_frames, 1u);
  EXPECT_EQ(second_window->ddx_accumulated_max, 1u);
  EXPECT_EQ(second_window->ddx_accumulated_extra_frames, 0u);
  EXPECT_EQ(second_window->ddx_pacing_misses, 0u);

  const auto reset = first.take_window(origin + 30s);
  ASSERT_TRUE(reset);
  EXPECT_EQ(reset->ddx_poll_timeouts, 0u);
  EXPECT_EQ(reset->ddx_wait_timeouts, 0u);
  EXPECT_EQ(reset->ddx_accumulated_frames, 0u);
  EXPECT_EQ(reset->ddx_accumulated_max, 0u);
  EXPECT_EQ(reset->ddx_accumulated_extra_frames, 0u);
  EXPECT_EQ(reset->ddx_pacing_misses, 0u);
}

TEST(DenbarStreamMetrics, NvencStagesUseIndependentSampleDenominators) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.start(origin);
  metrics.record_nvenc(20ms, true, {1ms, 2ms, 3ms, 4ms});
  metrics.record_nvenc(40ms, true, {3ms, 6ms, std::nullopt, 8ms});
  metrics.record_nvenc(60ms, true, {5ms, std::nullopt, std::nullopt, std::nullopt});
  metrics.record_nvenc(10ms, true);
  const auto window = metrics.take_window(origin + 10s);
  ASSERT_TRUE(window);
  EXPECT_EQ(window->nvenc_samples, 4u);
  EXPECT_EQ(window->nvenc_failures, 0u);
  EXPECT_EQ(window->nvenc_average_ms, 32.5);
  EXPECT_EQ(window->nvenc_max_ms, 60.0);
  EXPECT_EQ(window->nvenc_map_samples, 3u);
  EXPECT_EQ(window->nvenc_map_average_ms, 3.0);
  EXPECT_EQ(window->nvenc_map_max_ms, 5.0);
  EXPECT_EQ(window->nvenc_submit_samples, 2u);
  EXPECT_EQ(window->nvenc_submit_average_ms, 4.0);
  EXPECT_EQ(window->nvenc_submit_max_ms, 6.0);
  EXPECT_EQ(window->nvenc_wait_samples, 1u);
  EXPECT_EQ(window->nvenc_wait_average_ms, 3.0);
  EXPECT_EQ(window->nvenc_wait_max_ms, 3.0);
  EXPECT_EQ(window->nvenc_bitstream_samples, 2u);
  EXPECT_EQ(window->nvenc_bitstream_average_ms, 6.0);
  EXPECT_EQ(window->nvenc_bitstream_max_ms, 8.0);
}

TEST(DenbarStreamMetrics, NvencStagesIgnoreFailedMissingAndNegativeSamplesButKeepZero) {
  denbar::stream_metrics_t metrics;
  const denbar::stream_metrics_t::clock::time_point origin {};
  metrics.record_nvenc(10ms, true, {1ms, 2ms, 3ms, 4ms});
  metrics.start(origin);
  metrics.record_nvenc(100ms, false, {10ms, 20ms, 30ms, 40ms});
  metrics.record_nvenc(-1ns, true, {10ms, 20ms, 30ms, 40ms});
  metrics.record_nvenc(10ms, true);
  metrics.record_nvenc(20ms, true, {-1ns, -2ns, -3ns, -4ns});
  const auto invalid = metrics.take_window(origin + 10s);
  ASSERT_TRUE(invalid);
  EXPECT_EQ(invalid->nvenc_samples, 2u);
  EXPECT_EQ(invalid->nvenc_failures, 1u);
  EXPECT_EQ(invalid->nvenc_average_ms, 15.0);
  expect_no_nvenc_stages(*invalid);

  metrics.record_nvenc(0ns, true, {0ns, -1ns, std::nullopt, 0ns});
  metrics.record_nvenc(0ns, true, {std::nullopt, 0ns, -1ns, std::nullopt});
  const auto synchronous = metrics.take_window(origin + 20s);
  ASSERT_TRUE(synchronous);
  EXPECT_EQ(synchronous->nvenc_samples, 2u);
  EXPECT_EQ(synchronous->nvenc_average_ms, 0.0);
  EXPECT_EQ(synchronous->nvenc_map_samples, 1u);
  EXPECT_EQ(synchronous->nvenc_map_average_ms, 0.0);
  EXPECT_EQ(synchronous->nvenc_map_max_ms, 0.0);
  EXPECT_EQ(synchronous->nvenc_submit_samples, 1u);
  EXPECT_EQ(synchronous->nvenc_submit_average_ms, 0.0);
  EXPECT_EQ(synchronous->nvenc_submit_max_ms, 0.0);
  EXPECT_EQ(synchronous->nvenc_wait_samples, 0u);
  EXPECT_FALSE(synchronous->nvenc_wait_average_ms);
  EXPECT_FALSE(synchronous->nvenc_wait_max_ms);
  EXPECT_EQ(synchronous->nvenc_bitstream_samples, 1u);
  EXPECT_EQ(synchronous->nvenc_bitstream_average_ms, 0.0);
  EXPECT_EQ(synchronous->nvenc_bitstream_max_ms, 0.0);
}

TEST(DenbarStreamMetrics, NvencStagesResetAcrossWindowsAndStayIsolatedAcrossSessions) {
  denbar::stream_metrics_t first;
  denbar::stream_metrics_t second;
  const denbar::stream_metrics_t::clock::time_point origin {};
  first.start(origin);
  second.start(origin);
  first.record_nvenc(20ms, true, {1ms, 2ms, 3ms, 4ms});
  const auto observed = first.take_window(origin + 10s);
  const auto other_session = second.take_window(origin + 10s);
  ASSERT_TRUE(observed);
  ASSERT_TRUE(other_session);
  EXPECT_EQ(observed->nvenc_map_samples, 1u);
  EXPECT_EQ(observed->nvenc_submit_samples, 1u);
  EXPECT_EQ(observed->nvenc_wait_samples, 1u);
  EXPECT_EQ(observed->nvenc_bitstream_samples, 1u);
  expect_no_nvenc_stages(*other_session);

  first.record_nvenc(10ms, true);
  const auto missing = first.take_window(origin + 20s);
  ASSERT_TRUE(missing);
  EXPECT_EQ(missing->nvenc_samples, 1u);
  expect_no_nvenc_stages(*missing);

  first.record_nvenc(40ms, true, {5ms, 6ms, 7ms, 8ms});
  first.start(origin + 25s);
  const auto fresh = first.take_window(origin + 30s);
  ASSERT_TRUE(fresh);
  EXPECT_EQ(fresh->nvenc_map_samples, 1u);
  EXPECT_EQ(fresh->nvenc_map_average_ms, 5.0);
  EXPECT_EQ(fresh->nvenc_map_max_ms, 5.0);
  EXPECT_EQ(fresh->nvenc_submit_samples, 1u);
  EXPECT_EQ(fresh->nvenc_submit_average_ms, 6.0);
  EXPECT_EQ(fresh->nvenc_submit_max_ms, 6.0);
  EXPECT_EQ(fresh->nvenc_wait_samples, 1u);
  EXPECT_EQ(fresh->nvenc_wait_average_ms, 7.0);
  EXPECT_EQ(fresh->nvenc_wait_max_ms, 7.0);
  EXPECT_EQ(fresh->nvenc_bitstream_samples, 1u);
  EXPECT_EQ(fresh->nvenc_bitstream_average_ms, 8.0);
  EXPECT_EQ(fresh->nvenc_bitstream_max_ms, 8.0);
}

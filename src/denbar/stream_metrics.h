/**
 * @file src/denbar/stream_metrics.h
 * @brief Per-session capture, NVENC and complete-frame send observations.
 */
#pragma once

// standard includes
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string_view>
#include <utility>

// local includes
#include "src/nvenc/nvenc_frame_timings.h"

namespace denbar {
  /**
   * @brief Counters from one actual elapsed window, never physical presentation evidence.
   */
  struct frame_window_t {
    std::chrono::steady_clock::duration elapsed {};  ///< Actual time since the preceding snapshot.
    std::uint64_t captured {};  ///< Successful capture callbacks, including pointer-only updates.
    std::uint64_t desktop_updated {};  ///< Captures whose backend reports a desktop update.
    std::uint64_t pointer_only {};  ///< Captures without a backend desktop update.
    double capture_fps {};  ///< Backend desktop updates per elapsed second, not distinct content frames.
    std::uint64_t nvenc_samples {};  ///< Successful NVENC calls with a measured duration.
    std::uint64_t nvenc_failures {};  ///< Failed NVENC calls, excluded from timing aggregates.
    std::optional<double> nvenc_average_ms;  ///< Mean successful call duration; absent without samples.
    std::optional<double> nvenc_max_ms;  ///< Largest successful call duration; absent without samples.
    std::uint64_t sent {};  ///< Complete frames whose send path succeeded, once per frame.
    std::uint64_t send_failures {};  ///< Frames whose send path failed, once per frame.
    double send_fps {};  ///< Successful complete-frame sends per elapsed second.
    std::uint64_t repeated {};  ///< Successful sends without a new capture timestamp.
    std::uint64_t ddx_poll_timeouts {};  ///< AcquireNextFrame timeouts from nonblocking polls.
    std::uint64_t ddx_wait_timeouts {};  ///< AcquireNextFrame timeouts from blocking waits.
    std::uint64_t ddx_accumulated_frames {};  ///< Sum of successful AcquireNextFrame AccumulatedFrames values.
    std::uint32_t ddx_accumulated_max {};  ///< Largest successful AccumulatedFrames value, or zero.
    std::uint64_t ddx_accumulated_extra_frames {};  ///< Sum of max(AccumulatedFrames - 1, 0), not measured transport loss.
    std::uint64_t ddx_pacing_misses {};  ///< Missed DDX capture pacing deadlines.
    std::uint64_t nvenc_map_samples {};  ///< Successful calls with nonnegative map-input timing.
    std::optional<double> nvenc_map_average_ms;  ///< Mean mapping duration over its own samples.
    std::optional<double> nvenc_map_max_ms;  ///< Largest mapping duration; absent without samples.
    std::uint64_t nvenc_submit_samples {};  ///< Successful calls with nonnegative submission timing.
    std::optional<double> nvenc_submit_average_ms;  ///< Mean submission duration over its own samples.
    std::optional<double> nvenc_submit_max_ms;  ///< Largest submission duration; absent without samples.
    std::uint64_t nvenc_wait_samples {};  ///< Successful calls with nonnegative async-wait timing.
    std::optional<double> nvenc_wait_average_ms;  ///< Mean async-wait duration over its own samples.
    std::optional<double> nvenc_wait_max_ms;  ///< Largest async-wait duration; absent without samples.
    std::uint64_t nvenc_bitstream_samples {};  ///< Successful calls with nonnegative bitstream timing.
    std::optional<double> nvenc_bitstream_average_ms;  ///< Mean bitstream duration over its own samples.
    std::optional<double> nvenc_bitstream_max_ms;  ///< Largest bitstream duration; absent without samples.
  };

  /**
   * @brief Mutex-protected observations owned by exactly one transport session.
   * @details Keep this instance across encoder recreation. A new run owns a new instance.
   */
  class stream_metrics_t {
  public:
    using clock = std::chrono::steady_clock;  ///< Monotonic window and duration clock.

    /**
     * @brief Start observation after video ping succeeds; subsequent calls preserve the window.
     * @param now Start time, injectable for deterministic tests.
     */
    void start(clock::time_point now = clock::now());
    /**
     * @brief Count a successful capture callback after observation has started.
     * @param desktop_updated Whether the capture backend reports new desktop content.
     */
    void record_capture(bool desktop_updated);
    /**
     * @brief Count a DDX timeout without treating it as a successful capture or send failure.
     * @param nonblocking Whether AcquireNextFrame was called with a zero timeout.
     */
    void record_ddx_timeout(bool nonblocking);
    /**
     * @brief Accumulate backend values from a successful AcquireNextFrame call, including zero.
     * @param accumulated_frames DXGI_OUTDUPL_FRAME_INFO::AccumulatedFrames observed by the caller.
     */
    void record_ddx_acquired(std::uint32_t accumulated_frames);
    /**
     * @brief Count a missed DDX pacing deadline after observation has started.
     */
    void record_ddx_pacing_miss();
    /**
     * @brief Count an NVENC call; successful nonnegative durations contribute timing samples.
     * @param duration Measured host call duration, including waits inside that call.
     * @param success Whether the call produced an encoded frame.
     * @param timings Independently optional stage durations for the same call.
     */
    void record_nvenc(clock::duration duration, bool success, const nvenc::frame_timings_t &timings = {});
    /**
     * @brief Count a complete frame after all FEC blocks, never once per packet or block.
     * @param success Whether the complete frame send path succeeded.
     * @param repeated Whether the frame lacked a new capture timestamp.
     */
    void record_send(bool success, bool repeated);
    /**
     * @brief Record actual ENet control channel connection or teardown.
     *
     * @param connected Whether the control peer has established the channel.
     */
    void control_connected(bool connected);
    /**
     * @brief Inspect live delivery independently of drained reporting windows.
     *
     * @return Control connection state followed by successful complete video delivery.
     */
    std::pair<bool, bool> delivery();
    /**
     * @brief Drain a window after at least ten seconds, including an empty observed window.
     * @param now Snapshot time, injectable for deterministic tests.
     * @return Actual elapsed observations, or no window before start or before ten seconds.
     */
    std::optional<frame_window_t> take_window(clock::time_point now = clock::now());
    /**
     * @brief Emit Info summaries every ten seconds, with stop-aware waits and no locked logging.
     * @param token Cancellation request from the session-owned reporter thread.
     * @param run_id Public correlation identifier for this session.
     */
    void report(std::stop_token token, std::string_view run_id);

  private:
    std::mutex mutex_;  ///< Protects lifecycle, counters and accumulated durations.
    std::condition_variable_any wake_;  ///< Wakes the reporter on start or stop request.
    bool started_ {};  ///< False until the video ping has succeeded.
    bool connected_ {};  ///< True after a control connect and before disconnect.
    bool sent_ {};  ///< Sticky after the first complete successful send.
    clock::time_point window_started_ {};  ///< Origin for the current observation window.
    frame_window_t pending_;  ///< Counters not yet included in a completed snapshot.
    double nvenc_total_ms_ {};  ///< Sum of successful measured NVENC call durations.
    double nvenc_map_total_ms_ {};  ///< Sum of valid map-input durations from successful calls.
    double nvenc_submit_total_ms_ {};  ///< Sum of valid submission durations from successful calls.
    double nvenc_wait_total_ms_ {};  ///< Sum of valid async-wait durations from successful calls.
    double nvenc_bitstream_total_ms_ {};  ///< Sum of valid bitstream durations from successful calls.
  };
}  // namespace denbar

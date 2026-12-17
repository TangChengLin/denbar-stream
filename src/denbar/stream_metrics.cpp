/**
 * @file src/denbar/stream_metrics.cpp
 * @brief Per-session operation counters with elapsed-time windows.
 */

// standard includes
#include <algorithm>
#include <format>
#include <string>

// local includes
#include "src/logging.h"
#include "stream_metrics.h"

namespace denbar {
  namespace {
    constexpr auto window_interval = std::chrono::seconds {10};  ///< Minimum summary interval.

    /**
     * @brief Aggregate an observed nonnegative stage duration while the caller holds the metrics lock.
     * @param duration Optional duration from one successful NVENC call.
     * @param samples Number of valid observations for this stage.
     * @param total_ms Sum of this stage's valid measured durations.
     * @param maximum_ms Largest valid observation, or unknown before the first sample.
     */
    void record_stage(const std::optional<stream_metrics_t::clock::duration> &duration, std::uint64_t &samples, double &total_ms, std::optional<double> &maximum_ms) {
      if (!duration || *duration < stream_metrics_t::clock::duration::zero()) {
        return;
      }
      const auto milliseconds = std::chrono::duration<double, std::milli> {*duration}.count();
      ++samples;
      total_ms += milliseconds;
      maximum_ms = std::max(maximum_ms.value_or(0.0), milliseconds);
    }
  }  // namespace

  void stream_metrics_t::start(clock::time_point now) {
    {
      std::lock_guard lock(mutex_);
      if (started_) {
        return;
      }
      started_ = true;
      window_started_ = now;
    }
    wake_.notify_all();
  }

  void stream_metrics_t::record_capture(bool desktop_updated) {
    std::lock_guard lock(mutex_);
    if (!started_) {
      return;
    }
    ++pending_.captured;
    if (desktop_updated) {
      ++pending_.desktop_updated;
    } else {
      ++pending_.pointer_only;
    }
  }

  void stream_metrics_t::record_nvenc(clock::duration duration, bool success, const nvenc::frame_timings_t &timings) {
    std::lock_guard lock(mutex_);
    if (!started_) {
      return;
    }
    if (!success) {
      ++pending_.nvenc_failures;
      return;
    }
    if (duration < clock::duration::zero()) {
      return;
    }
    const auto milliseconds = std::chrono::duration<double, std::milli> {duration}.count();
    ++pending_.nvenc_samples;
    nvenc_total_ms_ += milliseconds;
    pending_.nvenc_max_ms = std::max(pending_.nvenc_max_ms.value_or(0.0), milliseconds);
    record_stage(timings.map_input, pending_.nvenc_map_samples, nvenc_map_total_ms_, pending_.nvenc_map_max_ms);
    record_stage(timings.submit, pending_.nvenc_submit_samples, nvenc_submit_total_ms_, pending_.nvenc_submit_max_ms);
    record_stage(timings.async_wait, pending_.nvenc_wait_samples, nvenc_wait_total_ms_, pending_.nvenc_wait_max_ms);
    record_stage(timings.bitstream, pending_.nvenc_bitstream_samples, nvenc_bitstream_total_ms_, pending_.nvenc_bitstream_max_ms);
  }

  void stream_metrics_t::record_ddx_timeout(bool nonblocking) {
    std::lock_guard lock(mutex_);
    if (!started_) {
      return;
    }
    if (nonblocking) {
      ++pending_.ddx_poll_timeouts;
    } else {
      ++pending_.ddx_wait_timeouts;
    }
  }

  void stream_metrics_t::record_ddx_acquired(std::uint32_t accumulated_frames) {
    std::lock_guard lock(mutex_);
    if (!started_) {
      return;
    }
    pending_.ddx_accumulated_frames += accumulated_frames;
    pending_.ddx_accumulated_max = std::max(pending_.ddx_accumulated_max, accumulated_frames);
    if (accumulated_frames > 1) {
      pending_.ddx_accumulated_extra_frames += accumulated_frames - 1;
    }
  }

  void stream_metrics_t::record_ddx_pacing_miss() {
    std::lock_guard lock(mutex_);
    if (started_) {
      ++pending_.ddx_pacing_misses;
    }
  }

  void stream_metrics_t::record_send(bool success, bool repeated) {
    std::lock_guard lock(mutex_);
    if (!started_) {
      return;
    }
    if (!success) {
      ++pending_.send_failures;
      return;
    }
    sent_ = true;
    ++pending_.sent;
    if (repeated) {
      ++pending_.repeated;
    }
  }

  void stream_metrics_t::control_connected(bool connected) {
    std::lock_guard lock(mutex_);
    connected_ = connected;
  }

  std::pair<bool, bool> stream_metrics_t::delivery() {
    std::lock_guard lock(mutex_);
    return {connected_, sent_};
  }

  std::optional<frame_window_t> stream_metrics_t::take_window(clock::time_point now) {
    std::lock_guard lock(mutex_);
    if (!started_ || now < window_started_ || now - window_started_ < window_interval) {
      return std::nullopt;
    }
    auto window = pending_;
    window.elapsed = now - window_started_;
    const auto seconds = std::chrono::duration<double> {window.elapsed}.count();
    window.capture_fps = window.desktop_updated / seconds;
    window.send_fps = window.sent / seconds;
    if (window.nvenc_samples) {
      window.nvenc_average_ms = nvenc_total_ms_ / window.nvenc_samples;
    }
    if (window.nvenc_map_samples) {
      window.nvenc_map_average_ms = nvenc_map_total_ms_ / window.nvenc_map_samples;
    }
    if (window.nvenc_submit_samples) {
      window.nvenc_submit_average_ms = nvenc_submit_total_ms_ / window.nvenc_submit_samples;
    }
    if (window.nvenc_wait_samples) {
      window.nvenc_wait_average_ms = nvenc_wait_total_ms_ / window.nvenc_wait_samples;
    }
    if (window.nvenc_bitstream_samples) {
      window.nvenc_bitstream_average_ms = nvenc_bitstream_total_ms_ / window.nvenc_bitstream_samples;
    }
    pending_ = {};
    nvenc_total_ms_ = 0.0;
    nvenc_map_total_ms_ = 0.0;
    nvenc_submit_total_ms_ = 0.0;
    nvenc_wait_total_ms_ = 0.0;
    nvenc_bitstream_total_ms_ = 0.0;
    window_started_ = now;
    return window;
  }

  void stream_metrics_t::report(std::stop_token token, std::string_view run_id) {
    const std::string owned_run_id {run_id};
    std::unique_lock lock(mutex_);
    wake_.wait(lock, token, [this]() {
      return started_;
    });
    while (!token.stop_requested()) {
      wake_.wait_until(lock, token, window_started_ + window_interval, []() {
        return false;
      });
      if (token.stop_requested()) {
        return;
      }
      lock.unlock();
      if (const auto window = take_window()) {
        const auto measured = [](const std::optional<double> &value) {
          return value ? std::format("{:.3f}", *value) : std::string {"unknown"};
        };
        BOOST_LOG(info) << std::format(
          "Denbar stream metrics runId={} windowSeconds={:.6f} captured={} desktopUpdated={} pointerOnly={} captureFps={:.3f} nvencSamples={} nvencFailures={} nvencAvgMs={} nvencMaxMs={} sent={} sendFailures={} sendFps={:.3f} repeated={} ddxPollTimeouts={} ddxWaitTimeouts={} ddxAccumulatedFrames={} ddxAccumulatedMax={} ddxAccumulatedExtraFrames={} ddxPacingMisses={} nvencMapSamples={} nvencMapAvgMs={} nvencMapMaxMs={} nvencSubmitSamples={} nvencSubmitAvgMs={} nvencSubmitMaxMs={} nvencWaitSamples={} nvencWaitAvgMs={} nvencWaitMaxMs={} nvencBitstreamSamples={} nvencBitstreamAvgMs={} nvencBitstreamMaxMs={}",
          owned_run_id,
          std::chrono::duration<double> {window->elapsed}.count(),
          window->captured,
          window->desktop_updated,
          window->pointer_only,
          window->capture_fps,
          window->nvenc_samples,
          window->nvenc_failures,
          measured(window->nvenc_average_ms),
          measured(window->nvenc_max_ms),
          window->sent,
          window->send_failures,
          window->send_fps,
          window->repeated,
          window->ddx_poll_timeouts,
          window->ddx_wait_timeouts,
          window->ddx_accumulated_frames,
          window->ddx_accumulated_max,
          window->ddx_accumulated_extra_frames,
          window->ddx_pacing_misses,
          window->nvenc_map_samples,
          measured(window->nvenc_map_average_ms),
          measured(window->nvenc_map_max_ms),
          window->nvenc_submit_samples,
          measured(window->nvenc_submit_average_ms),
          measured(window->nvenc_submit_max_ms),
          window->nvenc_wait_samples,
          measured(window->nvenc_wait_average_ms),
          measured(window->nvenc_wait_max_ms),
          window->nvenc_bitstream_samples,
          measured(window->nvenc_bitstream_average_ms),
          measured(window->nvenc_bitstream_max_ms)
        );
      }
      lock.lock();
    }
  }
}  // namespace denbar

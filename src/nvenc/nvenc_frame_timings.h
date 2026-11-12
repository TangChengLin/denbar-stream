/**
 * @file src/nvenc/nvenc_frame_timings.h
 * @brief SDK-neutral wall-clock timings for one NVENC frame.
 */
#pragma once

// standard includes
#include <chrono>
#include <optional>

namespace nvenc {
  /**
   * @brief Time spent in stages reached by one encode call.
   */
  struct frame_timings_t {
    using duration = std::chrono::steady_clock::duration;  ///< Monotonic host time.

    std::optional<duration> map_input;  ///< Input resource mapping.
    std::optional<duration> submit;  ///< Picture submission.
    std::optional<duration> async_wait;  ///< Wait for the asynchronous completion event.
    std::optional<duration> bitstream;  ///< Bitstream lock and copy.
  };
}  // namespace nvenc

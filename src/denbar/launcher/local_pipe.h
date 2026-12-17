/**
 * @file src/denbar/launcher/local_pipe.h
 * @brief One-way local service-to-launcher notifications. The client never sends data.
 */
#pragma once

// standard includes
#include <cstdint>

namespace denbar::instance {
  inline constexpr wchar_t game_pipe[] = LR"(\\.\pipe\denbar-instance-LAB_GAME_01)";  ///< First-instance, local-only pipe.

  /** @brief A graceful-close request names a previously opened game process, never a shell command. */
  struct close_request_t {
    std::uint64_t created {};  ///< Creation time to defend against PID reuse.
    std::uint32_t pid {};  ///< Only the verified game process.
    std::uint32_t reserved {};  ///< Must be zero.
  };
}  // namespace denbar::instance

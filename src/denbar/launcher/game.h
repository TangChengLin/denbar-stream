/**
 * @file src/denbar/launcher/game.h
 * @brief Local one-title authorization and process evidence, independent of gateway serialization.
 */
#pragma once

// standard includes
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace denbar::instance {
  /** @brief Progress of the actual title, independent of its launcher lifetime. */
  enum class game_phase_e {
    waiting,  ///< No title yet, authorized launcher may connect once.
    running,  ///< The verified game process is active.
    exited,  ///< Process handle signaled with a real exit code.
    failed,  ///< Missing, wrong or ambiguous launch evidence.
  };

  /** @brief A permit is useful only to the fixed protected media entry on this host. */
  struct permit_t {
    std::string session;  ///< One lease ULID.
    std::string generation;  ///< Unrepeatable launch ID.
    std::string version;  ///< Locally verified installation.
    std::int64_t expires;  ///< Latest start time in UTC milliseconds.
  };

  /** @brief Process identity is the tuple of generation, PID and Windows creation time. */
  struct game_state_t {
    game_phase_e phase = game_phase_e::failed;  ///< Default is never a launch.
    std::string generation;  ///< Permit used to launch this game.
    std::uint32_t pid {};  ///< Actual game process.
    std::uint64_t created {};  ///< Windows FILETIME of process creation.
    std::uint32_t exit_code {};  ///< Meaningful only for an exited game.
    bool launcher_alive {};  ///< A dead launcher alone is not a game exit.
  };

  /** @brief Only the isolated game build implements these operations against Windows. */
  struct game_port_t {
    std::function<bool(const permit_t &)> arm;  ///< Open the one-shot local pipe after client proof.
    std::function<game_state_t()> observe;  ///< Poll the handle even if the launcher has already gone.
    std::function<bool(std::string_view, bool)> freeze;  ///< Cancel a pending permit or request graceful stop after no-save confirmation.
  };

  /**
   * @brief Validate the form of a protected manifest's relative executable path.
   *
   * @param relative Slash-separated path under the approved installation root.
   * @return True for a permitted relative executable name with no arguments.
   */
  inline bool game_path(std::string_view relative) {
    if (!relative.ends_with(".exe") || relative.size() > 512 || !relative.contains('/') || relative.find_first_of("\\:\"*?<>|\r\n\t") != relative.npos || relative.contains('\0')) {
      return false;
    }
    while (!relative.empty()) {
      const auto end = relative.find('/');
      const auto component = relative.substr(0, end);
      if (component.empty() || component.front() == '.' || component.back() == '.' || component.back() == ' ') {
        return false;
      }
      if (end == relative.npos) {
        break;
      }
      relative.remove_prefix(end + 1);
    }
    return true;
  }
}  // namespace denbar::instance

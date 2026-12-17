/**
 * @file src/denbar/instance/game_lease.cpp
 * @brief Tie a locally verified game process to exactly one authorized lease.
 */
// local includes
#include "lease.h"

namespace denbar::instance {
  void lease_t::attach_game(game_port_t &port) {
    if (games_ || !port.arm || !port.observe || !port.freeze) {
      throw std::invalid_argument("invalid game port");
    }
    games_ = &port;
  }

  bool lease_t::arm_game() {
    if (!games_ || state_.contains("launch")) {
      return false;
    }
    const permit_t permit {state_.at("session"), new_id(), state_.at("version"), state_.at("expires")};
    state_["launch"] = permit.generation;
    save("arming");
    // A restart in this interval means unknown process ownership. Never recreate the permit.
    return games_->arm(permit);
  }

  bool lease_t::poll_game() {
    if (!games_ || !state_.contains("launch") || state_.contains("exitCode")) {
      return false;
    }
    const auto game = games_->observe();
    if (game.generation != state_.at("launch").get<std::string>() || game.phase == game_phase_e::failed) {
      return false;
    }
    if (game.phase == game_phase_e::waiting) {
      return !state_.contains("gamePid") && !game.pid && !game.created;
    }
    if (!game.pid || !game.created || (state_.contains("gamePid") && (state_.at("gamePid") != game.pid || state_.at("gameCreated") != game.created))) {
      return false;
    }
    const bool changed = !state_.contains("gamePid") || state_.at("launcherAlive") != game.launcher_alive;
    state_["gamePid"] = game.pid;
    state_["gameCreated"] = game.created;
    state_["launcherAlive"] = game.launcher_alive;
    if (game.phase == game_phase_e::exited) {
      state_["exitCode"] = game.exit_code;
      save("frozen");
      event("GAME_EXITED", game.exit_code ? "process_exit_nonzero" : "process_exit_zero");
      return false;
    }
    if (changed) {
      save("authorized");
    }
    return game.phase == game_phase_e::running;
  }

  bool lease_t::freeze_game(bool stop) {
    if (!state_.contains("launch") || state_.value("gameStopped", false)) {
      return true;
    }
    if (!games_) {
      return false;
    }
    try {
      if (!games_->freeze(state_.at("launch").get<std::string>(), stop)) {
        return false;
      }
    } catch (const std::exception &) {
      // An unknown game must not prevent revocation of a separately verified certificate.
      return false;
    }
    state_["gameStopped"] = true;
    save("frozen");
    return true;
  }
}  // namespace denbar::instance

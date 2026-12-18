/**
 * @file src/denbar/instance/simulator.cpp
 * @brief Execute published commands against a private, durable virtual image only.
 */
// local includes
#include "simulator.h"

namespace denbar::instance {
  void simulator_t::enroll(command_journal_t &journal, const json &owner) {
    if (!journal.checkpoint().is_null() || journal.unfinished() || !journal.last_completed().empty()) {
      throw std::invalid_argument("simulation already enrolled");
    }
    journal.checkpoint({{"owner", owner}, {"phase", "idle"}, {"bootId", new_id()}, {"imageGeneration", 0}, {"prepareCount", 0}, {"recycleCount", 0}});
  }

  simulator_t::simulator_t(command_journal_t &journal, const json &owner, std::function<std::int64_t()> clock):
      journal_(journal),
      clock_(std::move(clock)),
      state_(journal.checkpoint()) {
    if (state_.at("owner") != owner || !ulid(state_.at("bootId").get<std::string>())) {
      throw std::invalid_argument("simulation enrollment mismatch");
    }
    const auto &phase = state_.at("phase");
    const auto count = state_.at("imageGeneration").get<std::uint64_t>();
    const bool active = phase == "prepared" || phase == "recycled";
    if (journal_.unfinished() || (phase != "idle" && !active) || (active ? !ulid(state_.value("session", "")) : state_.contains("session")) || state_.at("prepareCount") != count + active || state_.at("recycleCount") != count + (phase == "recycled")) {
      quarantine();
    } else {
      // Prove the database is writable on each process start, before advertising readiness.
      journal_.checkpoint(state_);
    }
  }

  bool simulator_t::ready() const {
    return !held_.load();
  }

  void simulator_t::quarantine() {
    // Publish unavailability even if an in-flight virtual commit has not yet returned.
    held_.store(true);
    std::lock_guard guard(storage_);
    isolate();
  }

  void simulator_t::isolate() {
    held_.store(true);
    state_["phase"] = "quarantined";
    journal_.checkpoint(state_);
  }

  std::string simulator_t::execute(const json &frame, bool reconcile, const std::function<bool()> &check) {
    std::lock_guard guard(storage_);
    if (!ready() || reconcile) {
      isolate();
      return "reconciliation_required";
    }
    const auto &kind = frame.at("type");
    if (kind != "cmd.prepare" && kind != "cmd.recycle" && kind != "cmd.restore") {
      return "unsupported_command";
    }
    const auto &payload = frame.at("payload");
    const auto issued = frame.at("ts").get<std::int64_t>();
    const auto expired = [&] {
      const auto now = clock_();
      return now < issued || now - issued >= (kind == "cmd.prepare" ? 90000 : 600000);
    };
    if (expired()) {
      isolate();
      return "command_expired";
    }
    if (!check()) {
      return "self_check_failed";
    }
    auto next = state_;
    const auto generation = state_.at("imageGeneration").get<std::uint64_t>();
    if (kind == "cmd.prepare") {
      if (payload.at("gameId") != "simulator-game") {
        return "game_unavailable";
      }
      if (state_.at("phase") != "idle") {
        return "invalid_phase";
      }
      next["session"] = payload.at("sessionId");
      next["prepareCount"] = generation + 1;
      next["phase"] = "prepared";
    } else if (kind == "cmd.recycle") {
      if (state_.at("phase") != "prepared" || state_.at("session") != payload.at("sessionId")) {
        return "invalid_phase";
      }
      next["recycleCount"] = generation + 1;
      next["phase"] = "recycled";
    } else {
      if (state_.at("phase") != "recycled") {
        return "invalid_phase";
      }
      // Model an image reset and a fresh boot. Closing an entry alone cannot satisfy restore.
      next.erase("session");
      next["imageGeneration"] = generation + 1;
      next["bootId"] = new_id();
      next["phase"] = "idle";
    }
    journal_.checkpoint(next);
    state_ = std::move(next);
    if (!check()) {
      isolate();
      return "self_check_failed";
    }
    if (expired()) {
      isolate();
      return "command_expired";
    }
    return {};
  }
}  // namespace denbar::instance

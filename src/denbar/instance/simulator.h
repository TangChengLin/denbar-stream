/**
 * @file src/denbar/instance/simulator.h
 * @brief Synthetic v1 command policy, linked only by the loopback peer and native tests.
 */
#pragma once

// standard includes
#include <atomic>
#include <mutex>

// local includes
#include "protocol.h"

namespace denbar::instance {
  /** @brief A virtual image and session with no media, game, transfer or operating system handles. */
  class simulator_t {
  public:
    /**
     * @brief Bind an empty, dedicated journal to a single synthetic window.
     * @param journal Newly provisioned simulation database.
     * @param owner Public identity and certificate binding, never a role document.
     */
    static void enroll(command_journal_t &journal, const json &owner);

    /**
     * @brief Check enrollment and reconcile any unfinished operation before registration.
     * @param journal Dedicated simulation database.
     * @param owner Binding expected by this process.
     * @param clock UTC Unix milliseconds, injectable for deadline and crash tests.
     */
    simulator_t(command_journal_t &journal, const json &owner, std::function<std::int64_t()> clock = utc_ms);

    /**
     * @brief Read the latest reconciliation verdict without blocking the heartbeat worker.
     * @return False after an unknown outcome or identity conflict.
     */
    bool ready() const;

    /** @brief Stop accepting work until the owner reconciles this journal. */
    void quarantine();

    /**
     * @brief Apply one synthetic command on the serialized policy worker.
     * @param frame Validated v1 command with the original issue time.
     * @param reconcile True for an interrupted durable receipt.
     * @param check Current simulated host readiness, sampled before and after the effect.
     * @return Empty on success or a stable, non-sensitive reason.
     */
    std::string execute(const json &frame, bool reconcile, const std::function<bool()> &check);

  private:
    command_journal_t &journal_;  ///< Never shared with the installed service or direct trust.
    std::function<std::int64_t()> clock_;  ///< Absolute UTC for the original command deadline.
    std::atomic_bool held_ {};  ///< Cross-thread self-check latch.
    std::mutex storage_;  ///< Serializes a gateway conflict with the virtual image commit.
    json state_;  ///< Non-sensitive durable simulation checkpoint.
    /** @brief Commit a failed reconciliation while owning the simulation mutex. */
    void isolate();
  };
}  // namespace denbar::instance

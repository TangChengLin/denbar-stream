/**
 * @file src/denbar/session_policy.h
 * @brief One admission authority for streaming and idle-only configuration changes.
 */
#pragma once

// standard includes
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <string>

namespace denbar {
  using lease_token_t = std::uint64_t;  ///< Monotonic generation; zero is never a valid lease.
  /**
   * @brief Mutually exclusive host activities.
   */
  enum class admission_state_e {
    idle,  ///< No transport or configuration owns the host.
    reserved,  ///< Launch accepted; complete RTSP parameters are still unvalidated.
    active,  ///< A single transport owns capture, encoding and input.
    configuring,  ///< Configuration is being committed or awaiting restart.
  };

  /**
   * @brief Thread-safe admission state with generation-protected release and expiry.
   */
  class admission_gate {
  public:
    /**
     * @brief Reserve before any application, audio or display side effect.
     * @param client_id Paired client's public identity.
     * @return New token or busy/invalid identity error.
     */
    std::expected<lease_token_t, std::string> reserve(std::string client_id);
    /**
     * @brief Activate a reservation exactly once after final media validation.
     * @param token Reservation generation.
     * @return Whether the reservation was current and reserved.
     */
    bool activate(lease_token_t token);
    /**
     * @brief Idempotently release the matching transport generation.
     * @param token Reservation or active transport generation.
     */
    void release(lease_token_t token);
    /**
     * @brief Expire only a still-pending generation, never an activated transport.
     * @param token Generation captured by the handshake timer.
     * @return Whether a reservation expired.
     */
    bool expire_reserved(lease_token_t token);
    /**
     * @brief Check whether a generation still owns an unactivated handshake.
     * @param token Reservation generation.
     * @return True only for the matching Reserved owner.
     */
    bool is_reserved(lease_token_t token) const;
    /**
     * @brief Reserve idle-only configuration ownership.
     *
     * @return New token or busy error.
     */
    std::expected<lease_token_t, std::string> begin_config_update();
    /**
     * @brief Invalidate transport generations and hold admission closed during explicit stop cleanup.
     * @return New configuration token, or conflict with an existing configuration transaction.
     */
    std::expected<lease_token_t, std::string> begin_cancel();
    /**
     * @brief End the matching configuration transaction.
     *
     * @param token Configuration generation.
     */
    void end_config_update(lease_token_t token);
    /**
     * @brief Read the synchronized current activity.
     *
     * @return Host activity.
     */
    admission_state_e state() const;

  private:
    mutable std::mutex mutex_;  ///< Protects all gate state.
    lease_token_t generation_ {};  ///< Last issued generation, never recycled.
    admission_state_e state_ {admission_state_e::idle};  ///< Current exclusive owner type.
  };

  /**
   * @brief Shared lifetime owner transferred from launch state into the transport.
   */
  class admission_lease {
  public:
    /**
     * @brief Own an already-issued reservation.
     * @param gate Admission authority that outlives this lease.
     * @param token Issued generation.
     */
    admission_lease(admission_gate &gate, lease_token_t token);
    /**
     * @brief Release this generation when its last shared owner disappears.
     */
    ~admission_lease();
    admission_lease(const admission_lease &) = delete;
    admission_lease &operator=(const admission_lease &) = delete;
    /**
     * @brief Read the generation for stale-callback checks.
     *
     * @return Issued generation.
     */
    lease_token_t token() const;
    /**
     * @brief Activate this generation exactly once.
     *
     * @return True on transition.
     */
    bool activate();
    /**
     * @brief Release only a still-pending handshake, preserving active or newer transports.
     * @return Whether this reservation expired.
     */
    bool expire_reserved();
    /**
     * @brief Check whether this lease still owns an unactivated handshake.
     * @return True for the current Reserved generation.
     */
    bool is_reserved() const;
    /**
     * @brief Release immediately on handshake failure even if stale sockets still hold a reference.
     */
    void release();

  private:
    admission_gate &gate_;  ///< Authority that issued the token.
    const lease_token_t token_;  ///< Immutable generation for this lifetime.
  };

  /**
   * @brief Access the process-wide streaming/configuration admission authority.
   *
   * @return Singleton gate.
   */
  admission_gate &session_gate();
  /**
   * @brief Serialize launch, ANNOUNCE, expiry and explicit cancellation side effects.
   * @return Process-lifetime lifecycle mutex; acquire before session-slot and pending-queue locks.
   */
  std::mutex &session_lifecycle_mutex();
}  // namespace denbar

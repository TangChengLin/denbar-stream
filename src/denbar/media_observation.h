/**
 * @file src/denbar/media_observation.h
 * @brief Internal media observations collected only by the authenticated loopback listener.
 */
#pragma once

// standard includes
#include <string>
#include <vector>

// lib includes
#include <nlohmann/json_fwd.hpp>

namespace denbar {
  /** @brief A point-in-time transport observation collected under the RTSP slot lock. */
  struct transport_t {
    std::string run;  ///< Host-generated stream generation.
    std::string certificate;  ///< Internal paired PEM used only to derive a public digest.
    bool connected;  ///< Encrypted control channel actually connected.
    bool sent;  ///< A complete video frame was sent on this transport.
  };
}  // namespace denbar

namespace stream {
  struct session_t;

  namespace session {
    /**
     * @brief Collect one live session without taking its transport ownership.
     *
     * @param session Live media session inspected while its slot is held.
     * @return Transport identity, connection state and video delivery evidence.
     */
    denbar::transport_t observe(const session_t &session);
  }  // namespace session
}  // namespace stream

namespace rtsp_stream {
  /**
   * @brief Snapshot all live slots without running cleanup or waiting on the network.
   *
   * @return One transport observation for each live slot.
   */
  std::vector<denbar::transport_t> observations();
}  // namespace rtsp_stream

namespace input {
  /**
   * @brief Check initialization of the platform input backend.
   *
   * @return True when an initialized backend is available.
   */
  bool backend_initialized();
  /**
   * @brief Check for input retained across a pause or disconnect.
   *
   * @return True when both retained sessions and queued destruction tasks are absent.
   */
  bool retained_inputs_idle();
}  // namespace input

namespace nvhttp {
  /**
   * @brief Read current trust, entry, transport and input evidence under the host lifecycle gate.
   *
   * @return A local status object without raw certificates or credentials.
   */
  nlohmann::json instance_state();
}  // namespace nvhttp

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
    /** @brief Collect one live session without taking its transport ownership. */
    denbar::transport_t observe(const session_t &session);
  }  // namespace session
}  // namespace stream

namespace rtsp_stream {
  /** @brief Snapshot all live slots without running cleanup or waiting on the network. */
  std::vector<denbar::transport_t> observations();
}  // namespace rtsp_stream

namespace input {
  /** @brief True only after the platform input backend has actually initialized. */
  bool backend_initialized();
  /** @brief True when paused input sessions and their queued destruction tasks are both absent. */
  bool retained_inputs_idle();
}  // namespace input

namespace nvhttp {
  /** @brief Read current trust, entry, transport and input evidence under the host lifecycle gate. */
  nlohmann::json instance_state();
}  // namespace nvhttp

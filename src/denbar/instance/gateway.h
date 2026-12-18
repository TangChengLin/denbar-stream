/**
 * @file src/denbar/instance/gateway.h
 * @brief Outbound-only mutually authenticated instance WebSocket.
 */
#pragma once

// standard includes
#include <stop_token>

// local includes
#include "identity.h"
#include "protocol.h"

namespace denbar::instance {
  /** @brief One fresh gateway connection with its own identity and timer state. */
  struct connection_t {
    const identity_t &identity;  ///< A single validated role for the lifetime of the service.
    json inventory;  ///< Asset, private address, GPU and installed versions.
    std::function<json()> health;  ///< Nonblocking telemetry snapshot, null when unavailable.
    std::function<bool()> check;  ///< Current self-check verdict, independent of SCM status.
    std::function<std::string(const json &, bool)> execute;  ///< Local command result reason, empty on success.
    std::function<void()> conflict {};  ///< Optional isolation latch, called immediately on receipt of a conflict.
  };

  /**
   * @brief Serve one mTLS connection until shutdown, close or protocol failure.
   * @param connection Instance-only identity and nonblocking host samplers.
   * @param journal Exclusive durable command owner.
   * @param stop Service shutdown signal.
   * @param registered True when hello succeeded, to reset reconnect backoff.
   */
  void serve(const connection_t &connection, command_journal_t &journal, std::stop_token stop, bool &registered);
}  // namespace denbar::instance

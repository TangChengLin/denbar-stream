/**
 * @file src/denbar/instance/protocol.h
 * @brief Published instance v1 envelope and connection timers.
 */
#pragma once

// standard includes
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

// local includes
#include "command_journal.h"

namespace denbar::instance {
  /** @brief Return the current Unix time in milliseconds. */
  std::int64_t utc_ms();
  /** @brief Check the canonical 128-bit uppercase ULID representation. */
  bool ulid(std::string_view id);
  /** @brief Generate a timestamp-prefixed message ID with 80 independent random bits. */
  std::string new_id();
  /** @brief Strict JSON decoder that rejects duplicate keys, excessive nesting and oversized messages. */
  json decode(std::string_view text);
  /** @brief Validate a numeric unicast IPv4 literal. */
  bool unicast(std::string_view value);
  /** @brief Normalize a DER digest to upper case or return empty for invalid input. */
  std::string fingerprint(std::string value);
  /** @brief Read only the instance WSS destination from the role handed to this endpoint. */
  std::pair<std::string, std::string> gateway(const json &role);
  /** @brief Parse a registered inbound v1 message and project the recognized command attributes. */
  json inbound(std::string_view text);
  /** @brief Build a v1 notification, without response-only fields. */
  json envelope(const std::string &type, const json &payload);

  /** @brief Schedule ping and health independently on the monotonic connection clock. */
  class channel_t {
  public:
    /** @brief Construct the handshake and remember its exact response correlation. */
    json hello(json inventory, const std::string &last_completed);
    /** @brief Accept only successful replies to this connection's requests. */
    void reply(const json &message);
    /** @brief Is the gateway authenticated and the hello acknowledged? */
    bool ready() const;
    /** @brief Generate due frames. Missing telemetry suppresses only health. */
    std::vector<json> tick(std::int64_t elapsed_ms, const json &health);

  private:
    std::string greeting_;  ///< The only outstanding hello.
    bool ready_ {};  ///< True after the matching hello.result.
    std::deque<std::string> pending_;  ///< Outstanding heartbeats bounded by the offline timeout.
    std::int64_t ping_at_ {};  ///< Next heartbeat deadline.
    std::int64_t health_at_ {};  ///< Latest permitted interval for valid telemetry.
    json previous_;  ///< Previous health for change detection.
  };
}  // namespace denbar::instance

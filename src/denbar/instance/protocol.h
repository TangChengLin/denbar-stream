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
  /**
   * @brief Read the wall clock for v1 message timestamps.
   *
   * @return Milliseconds elapsed since the Unix epoch.
   */
  std::int64_t utc_ms();
  /**
   * @brief Check the canonical 128-bit uppercase ULID representation.
   *
   * @param id Candidate business or envelope identifier.
   * @return True for a 26-character ULID within the 128-bit range.
   */
  bool ulid(std::string_view id);
  /**
   * @brief Generate a timestamp-prefixed message ID with 80 independent random bits.
   *
   * @return A fresh ULID suitable for one outbound envelope.
   */
  std::string new_id();
  /**
   * @brief Strict JSON decoder that rejects duplicate keys, excessive nesting and oversized messages.
   *
   * @param text One bounded UTF-8 document.
   * @return The decoded value. Invalid or ambiguous input throws.
   */
  json decode(std::string_view text);
  /**
   * @brief Validate a numeric unicast IPv4 literal.
   *
   * @param value Address to validate without name resolution.
   * @return True for four canonical decimal octets in the supported unicast range.
   */
  bool unicast(std::string_view value);
  /**
   * @brief Normalize a certificate SHA-256 fingerprint.
   *
   * @param value Hexadecimal digest of the leaf certificate DER.
   * @return Uppercase hexadecimal, or an empty string for invalid input.
   */
  std::string fingerprint(std::string value);
  /**
   * @brief Read only the instance WSS destination from the role handed to this endpoint.
   *
   * @param role Local instance role document.
   * @return Validated host and decimal port for the instance WebSocket.
   */
  std::pair<std::string, std::string> gateway(const json &role);
  /**
   * @brief Parse a registered inbound v1 message and project the recognized command attributes.
   *
   * @param text Inbound JSON from the authenticated gateway.
   * @return A validated reply or a command containing only recognized payload fields.
   */
  json inbound(std::string_view text);
  /**
   * @brief Validate and serialize a published instance-to-gateway v1 frame.
   * @param message Complete request or notification including its stable retry identity.
   * @return Bounded UTF-8 JSON. Unknown actions and invalid fields throw before any write.
   */
  std::string outbound(const json &message);
  /**
   * @brief Build a v1 notification, without response-only fields.
   *
   * @param type Published notification name.
   * @param payload Message body for this notification.
   * @return A complete v1 envelope with a fresh ID and UTC timestamp.
   */
  json envelope(const std::string &type, const json &payload);

  /** @brief Schedule ping and health independently on the monotonic connection clock. */
  class channel_t {
  public:
    /**
     * @brief Construct the handshake and remember its exact response correlation.
     *
     * @param inventory Local host identity and installed entries.
     * @param last_completed Last durable completion ID, empty for a new journal.
     * @return The hello envelope to send first.
     */
    json hello(json inventory, const std::string &last_completed);
    /**
     * @brief Accept only successful replies to this connection's requests.
     *
     * @param message Validated hello or heartbeat response.
     */
    void reply(const json &message);
    /**
     * @brief Check registration for this connection.
     *
     * @return True after a successful correlated hello response.
     */
    bool ready() const;
    /**
     * @brief Generate due frames. Missing telemetry suppresses only health.
     *
     * @param elapsed_ms Monotonic milliseconds since the connection started.
     * @param health Current host telemetry, or null when unavailable.
     * @return Due ping and health notifications in send order.
     */
    std::vector<json> tick(std::int64_t elapsed_ms, const json &health);

  private:
    json greeting_;  ///< Immutable registration request including the original timestamp.
    std::int64_t retry_at_ {2000};  ///< Next permitted registration retry.
    bool ready_ {};  ///< True after the matching hello.result.
    std::deque<std::string> pending_;  ///< Outstanding heartbeats bounded by the offline timeout.
    std::int64_t ping_at_ {};  ///< Next heartbeat deadline.
    std::int64_t health_at_ {};  ///< Latest permitted interval for valid telemetry.
    json previous_;  ///< Previous health for change detection.
  };
}  // namespace denbar::instance

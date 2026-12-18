/**
 * @file tests/denbar/desktop_transcript.h
 * @brief Read-only cursor for D1 instance rows. No socket, subprotocol registration or durable raw messages.
 */
#pragma once

// test includes
#include "../tests_common.h"

#ifdef _WIN32
  // standard includes
  #include <algorithm>
  #include <set>
  #include <source_location>
  #include <stdexcept>

  // local includes
  #include "src/denbar/instance/lease.h"

namespace denbar::instance::testing_support {
  /** @brief Check direction, envelope, correlation and outcomes independently of the tested state machine. */
  class desktop_transcript_t {
  public:
    json rows;  ///< Approved, ephemeral steps for one scenario only.
    std::size_t position {};  ///< Next unconsumed step ordinal.
    unsigned error {};  ///< First failing assertion location, including exceptions caught by a policy callback.

    /** @brief Require a condition without ever copying the message or its content into diagnostics. */
    void check(bool condition, const std::source_location &source = std::source_location::current()) {
      if (!condition) {
        if (!error) {
          error = source.line();
        }
        throw std::invalid_argument("offline decision mismatch");
      }
    }

    /** @brief Determine if this projection ended, including intentionally short prefixes. */
    bool ended() const {
      return position == rows.size();
    }

    /** @brief Read only the current outer row for routing or an external precondition. */
    const json &row() const {
      return rows.at(position);
    }

    /** @brief Inspect the disjoint local action or protocol type, without dispatching the row itself. */
    std::string type() const {
      return row().contains("local") ? row().at("local").get<std::string>() : row().at("frame").at("type").get<std::string>();
    }

    /** @brief Check the computed decision only after the independent policy has produced it. */
    void decide(std::string_view decision) {
      check(row().at("channel") == "instance" && row().at("expect") == decision);
      ++position;
    }

    /** @brief Accept local assertions only when no message or direction is present. */
    void local(std::string_view action, std::string_view decision) {
      check(row().at("local") == action && !row().contains("frame") && !row().contains("from"));
      decide(decision);
    }

    /** @brief Read only a protocol frame, using the deployed codec for every ordinary v1 action. */
    json read(std::string_view sender, std::string_view expected, bool replay = false) {
      check(row().at("from") == sender && !row().contains("local") && row().at("channel") == "instance" && type() == expected);
      const auto &frame = row().at("frame");
      const auto id = frame.at("id").get<std::string>();
      const auto &ts = frame.at("ts");
      check(ulid(id) && ts.is_number_integer() && ts >= 0 && ts.get<std::uint64_t>() <= INT64_MAX);
      check(seen_.insert(id).second != replay);
      if (!expected.starts_with("lab.")) {
        return sender == "java" ? inbound(frame.dump()) : decode(outbound(frame));
      }
      check(expected == "lab.hostEvidence" || expected == "lab.prepareContext" || expected == "lab.pairingReport" || expected == "lab.hostEvidence.result" || expected == "lab.prepareContext.result" || expected == "lab.pairingReport.result");
      const bool response = expected.ends_with(".result");
      check(response == (sender == "java") && frame.size() == (response ? 8u : 5u));
      if (response) {
        check(frame.at("v").is_number_integer() && frame.at("v") == 1 && ulid(frame.at("re").get<std::string>()) && frame.at("msg").is_string() && frame.at("code").is_number_integer() && (frame.at("code") == 0 ? frame.at("payload").is_object() : frame.at("payload").is_null()));
      } else {
        check(frame.at("payload").is_object());
      }
      return decode(frame.dump());
    }

    /** @brief Verify a response against the outstanding identity, action and expected status. */
    json response(const json &request, int code, bool replay = false) {
      const auto frame = read("java", request.at("type").get<std::string>() + ".result", replay);
      check(frame.at("re") == request.at("id") && frame.at("code") == code && frame.at("ts") >= request.at("ts"));
      return frame;
    }

    /** @brief Compare a freshly generated notification with the fixture's deterministic payload. */
    json notification(std::string_view name, const json &body, std::string_view outcome = "accept") {
      const auto frame = read("peer", name);
      check(frame.at("payload") == body);
      decide(outcome);
      return frame;
    }

    /** @brief Require all business correlations without borrowing fields from another phase. */
    json correlations(const binding_t &binding) {
      check(ulid(binding.command) && ulid(binding.session) && ulid(binding.lease) && ulid(binding.attempt) && ulid(binding.boot) && binding.role == "desktop");
      return {{"commandId", binding.command}, {"sessionId", binding.session}, {"leaseId", binding.lease}, {"attemptId", binding.attempt}, {"bootId", binding.boot}, {"entryType", binding.role}};
    }

    /** @brief Validate UTC milliseconds as an integer within the Java signed long range. */
    std::int64_t time(const json &value) {
      check(value.is_number_integer() && value >= 0 && value.get<std::uint64_t>() <= INT64_MAX);
      return value.get<std::int64_t>();
    }

    /** @brief Check a draft request before using any of its fields to affect the simulated host. */
    bool valid_request(const json &frame) const {
      if (!frame.at("v").is_number_integer() || frame.at("v") != 1) {
        return false;
      }
      const auto &body = frame.at("payload");
      if (frame.at("type") == "lab.prepareContext") {
        return body.size() == 2 && ulid(body.value("commandId", "")) && ulid(body.value("sessionId", ""));
      }
      return body.value("entryType", "") == "desktop";
    }

  private:
    std::set<std::string> seen_;  ///< Replay requires an existing ID and equality of the original entire frame.
  };
}  // namespace denbar::instance::testing_support
#endif

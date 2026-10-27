/**
 * @file src/denbar/protocol.cpp
 * @brief Reject malformed or conflicting launch and final RTSP media parameters.
 */
// standard includes
#include <charconv>

// local includes
#include "protocol.h"

namespace denbar {
  std::expected<int, std::string> protocol_integer(std::string_view text) {
    int value {};
    if (text.empty() || text.front() < '0' || text.front() > '9') {
      return std::unexpected("invalid decimal protocol field");
    }
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc {} || end != text.data() + text.size()) {
      return std::unexpected("invalid or overflowing decimal protocol field");
    }
    return value;
  }

  std::expected<std::array<int, 3>, std::string> parse_launch_mode(std::string_view text) {
    std::array<int, 3> result;
    for (unsigned index = 0; index < result.size(); ++index) {
      const auto separator = text.find('x');
      if ((index < 2) != (separator != std::string_view::npos)) {
        return std::unexpected("launch mode requires exactly width x height x fps");
      }
      const auto value = protocol_integer(text.substr(0, separator));
      if (!value || *value == 0) {
        return std::unexpected("explicit launch dimensions and rate must be positive integers");
      }
      result[index] = *value;
      if (separator != std::string_view::npos) {
        text.remove_prefix(separator + 1);
      }
    }
    return result;
  }

  std::expected<void, std::string> validate_announce(const profile_t &profile, const mode_request_t &maximum, int configured, int dynamic_range, int chroma, int channels) {
    if (dynamic_range != 0 || chroma != 0 || (channels != 2 && channels != 6 && channels != 8) || configured < 0) {
      return std::unexpected("phase one requires SDR 4:2:0 and a supported audio layout");
    }
    if (const auto valid = validate_request(profile, maximum); !valid) {
      return valid;
    }
    if (configured != 0) {
      auto request = maximum;
      request.bitrate_kbps = configured;
      return validate_request(profile, request);
    }
    return {};
  }
}  // namespace denbar

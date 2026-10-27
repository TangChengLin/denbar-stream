/**
 * @file src/denbar/protocol.h
 * @brief Strict parsing at the unchanged Moonlight protocol boundary.
 */
#pragma once

// standard includes
#include <array>

// local includes
#include "profile.h"

namespace denbar {
  /**
   * @brief Parse a complete unsigned decimal protocol field bounded by int.
   * @param text Complete field, with no whitespace or suffix.
   * @return Nonnegative integer or validation error.
   */
  std::expected<int, std::string> protocol_integer(std::string_view text);
  /**
   * @brief Parse an explicitly present launch mode; absence is handled by the caller.
   * @param text Exactly width x height x fps with three positive integers.
   * @return Complete dimensions/rate or validation error; explicit zero is invalid.
   */
  std::expected<std::array<int, 3>, std::string> parse_launch_mode(std::string_view text);
  /**
   * @brief Check both client bitrate budgets before Sunshine applies FEC/audio deductions.
   * @param profile Immutable authority captured at launch.
   * @param maximum Request with the original maximum video bitrate.
   * @param configured Original configured bitrate, or zero for legacy clients.
   * @param dynamic_range Requested dynamic range (zero means SDR).
   * @param chroma Requested chroma sampling (zero means 4:2:0).
   * @param channels Requested supported audio layout.
   * @return Success or an explicit policy rejection.
   */
  std::expected<void, std::string> validate_announce(const profile_t &profile, const mode_request_t &maximum, int configured, int dynamic_range, int chroma, int channels);
}  // namespace denbar

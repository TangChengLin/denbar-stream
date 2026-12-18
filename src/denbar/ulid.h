/**
 * @file src/denbar/ulid.h
 * @brief Canonical Java command and session identifiers shared by the instance and the media service.
 */
#pragma once

// standard includes
#include <string_view>

namespace denbar {
  inline constexpr std::string_view ulid_alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";  ///< Crockford Base32 without ambiguous letters.

  /**
   * @brief Recognize the exact uppercase encoding of a 128-bit ULID.
   * @param value Identifier as issued, without padding, normalization or case folding.
   * @return True for exactly 26 characters with the two unused high bits clear.
   */
  constexpr bool is_ulid(std::string_view value) {
    return value.size() == 26 && value.front() <= '7' && value.find_first_not_of(ulid_alphabet) == std::string_view::npos;
  }
}  // namespace denbar

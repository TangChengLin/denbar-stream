/**
 * @file src/denbar/profile.h
 * @brief Versioned Denbar host policy and public client capabilities.
 */
#pragma once

// standard includes
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace denbar {
  /**
   * @brief A complete client media request, before transport overhead adjustments.
   */
  struct mode_request_t {
    std::string codec;  ///< Protocol codec name: h264 or hevc.
    int width {};  ///< Requested pixel width.
    int height {};  ///< Requested pixel height.
    int fps {};  ///< Requested distinct frames per second, not a measured rate.
    int bitrate_kbps {};  ///< Requested bitrate in kilobits per second.
  };

  /**
   * @brief One exact permitted media combination and its qualification evidence.
   */
  struct allowed_mode_t {
    std::string codec;  ///< h264 or hevc.
    int width {};  ///< Pixel width.
    int height {};  ///< Pixel height.
    int fps {};  ///< Requested frame rate.
    int max_bitrate_kbps {};  ///< Inclusive bitrate ceiling.
    std::string qualification;  ///< Experimental or Verified.
    std::string qualification_id;  ///< Evidence identifier required for Verified.
  };

  /**
   * @brief Authoritative capture, encoder and media policy for one host configuration.
   */
  struct profile_t {
    int schema_version {1};  ///< Supported schema version.
    std::string id;  ///< Unique profile identifier within a document.
    std::string revision;  ///< Configuration revision, independent of Moonlight wire messages.
    std::string capture;  ///< Phase-one Windows capture method, ddx.
    std::string encoder;  ///< quicksync or nvenc.
    std::string adapter_name;  ///< Requested DXGI description; not a unique device identity.
    std::string output_id;  ///< Requested display-device identifier.
    bool require_hardware {true};  ///< Require an actually initialized hardware encoder.
    bool allow_experimental {false};  ///< Explicit lab opt-in; never promotes qualification.
    std::vector<allowed_mode_t> allowed_modes;  ///< Complete allowed media tuples.
  };

  /**
   * @brief Persisted profile collection with one explicitly selected profile.
   */
  struct profiles_t {
    std::string active_profile_id;  ///< Identifier present exactly once in profiles.
    std::vector<profile_t> profiles;  ///< Profiles with unique identifiers.
  };

  /**
   * @brief Parse and strictly validate one profile, rejecting unknown or duplicate keys.
   * @param text JSON profile document.
   * @return Valid profile or a non-secret validation error.
   */
  std::expected<profile_t, std::string> parse_profile(std::string_view text);

  /**
   * @brief Share the qualification opt-in rule across export, admission and probing.
   * @param profile Authoritative policy.
   * @param mode Validated media tuple.
   * @return Whether the tuple is currently enabled.
   */
  bool mode_enabled(const profile_t &profile, const allowed_mode_t &mode);

  /**
   * @brief Parse a collection and verify uniqueness and the active reference.
   * @param text JSON collection document.
   * @return Valid collection or validation error.
   */
  std::expected<profiles_t, std::string> parse_profiles(std::string_view text);
  /**
   * @brief Serialize a validated profile without runtime state or secrets.
   *
   * @param profile Validated profile.
   * @return JSON document.
   */
  std::string serialize_profile(const profile_t &profile);
  /**
   * @brief Serialize the persisted profile collection.
   *
   * @param profiles Validated collection.
   * @return JSON document.
   */
  std::string serialize_profiles(const profiles_t &profiles);

  /**
   * @brief Validate a complete request against one exact allowed tuple.
   * @param profile Authoritative host profile.
   * @param request Client media parameters before overhead adjustments.
   * @return Success or a rejection reason.
   */
  std::expected<void, std::string> validate_request(const profile_t &profile, const mode_request_t &request);

  /**
   * @brief Validate only the fields provided by launch, retaining final RTSP authority.
   * @param profile Authoritative host profile.
   * @param width Requested width, or zero when absent.
   * @param height Requested height, or zero when absent.
   * @param fps Requested rate, or zero when absent.
   * @param hdr Whether HDR was requested.
   * @return Success when an enabled tuple can match, otherwise an error.
   */
  std::expected<void, std::string> validate_launch(const profile_t &profile, int width, int height, int fps, bool hdr);

  /**
   * @brief Export only the public schema, host ID, revision and enabled combinations.
   * @param profile Host policy; qualification labels remain unchanged.
   * @param host_id Public host identifier, never a credential.
   * @return JSON capabilities for the client's SettingsStore.
   */
  std::string export_host_profile(const profile_t &profile, std::string_view host_id);
}  // namespace denbar

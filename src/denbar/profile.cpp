/**
 * @file src/denbar/profile.cpp
 * @brief Strict parsing and matching for the Denbar host policy.
 */

// standard includes
#include <algorithm>
#include <set>
#include <stdexcept>
#include <tuple>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "profile.h"

namespace denbar {
  namespace {
    using json = nlohmann::json;  ///< The existing Sunshine JSON implementation.

    /**
     * @brief Parse bounded JSON while rejecting duplicate object keys.
     *
     * @param text Input.
     * @return Parsed value.
     */
    json read_json(std::string_view text) {
      if (text.size() > 1024 * 1024) {
        throw std::invalid_argument("profile document too large");
      }
      std::vector<std::set<std::string>> objects;
      return json::parse(text, [&](int depth, json::parse_event_t event, json &value) {
        if (depth > 16) {
          throw std::invalid_argument("profile nesting too deep");
        }
        if (event == json::parse_event_t::object_start) {
          objects.emplace_back();
        }
        if (event == json::parse_event_t::key && !objects.back().insert(value.get<std::string>()).second) {
          throw std::invalid_argument("duplicate field");
        }
        if (event == json::parse_event_t::object_end) {
          objects.pop_back();
        }
        return true;
      });
    }

    /**
     * @brief Enforce an object field allowlist.
     *
     * @param value Object.
     * @param keys Allowed fields.
     */
    void fields(const json &value, std::initializer_list<std::string_view> keys) {
      if (!value.is_object()) {
        throw std::invalid_argument("expected profile object");
      }
      for (const auto &[key, unused] : value.items()) {
        if (std::ranges::find(keys, key) == keys.end()) {
          throw std::invalid_argument("unknown profile field");
        }
      }
    }

    /**
     * @brief Read a bounded integer without floating-point conversion or narrowing overflow.
     *
     * @param object Parent.
     * @param key Field.
     * @param low Minimum.
     * @param high Maximum.
     * @return Integer.
     */
    int integer(const json &object, std::string_view key, int low, int high) {
      const auto &value = object.at(key);
      if (!value.is_number_integer() || value < low || value > high) {
        throw std::invalid_argument("invalid numeric profile field");
      }
      return value.get<int>();
    }

    /**
     * @brief Read text that cannot inject lines into generated configuration.
     *
     * @param object Parent.
     * @param key Field.
     * @param empty Whether empty text is permitted.
     * @return Text.
     */
    std::string string(const json &object, std::string_view key, bool empty = false) {
      const auto &value = object.at(key);
      if (!value.is_string()) {
        throw std::invalid_argument("expected text profile field");
      }
      auto result = value.get<std::string>();
      if ((!empty && result.empty()) || result.size() > 256 || std::ranges::any_of(result, [](unsigned char c) {
            return c < 32 || c == 127;
          })) {
        throw std::invalid_argument("invalid text profile field");
      }
      return result;
    }

    /**
     * @brief Read a strict JSON boolean.
     *
     * @param object Parent.
     * @param key Field.
     * @return Boolean value.
     */
    bool boolean(const json &object, std::string_view key) {
      if (!object.at(key).is_boolean()) {
        throw std::invalid_argument("expected boolean profile field");
      }
      return object.at(key).get<bool>();
    }

    /**
     * @brief Check whether policy enables a candidate.
     *
     * @param profile Policy.
     * @param mode Candidate.
     * @return Enabled status.
     */
    bool enabled(const profile_t &profile, const allowed_mode_t &mode) {
      return mode_enabled(profile, mode);
    }

    /**
     * @brief Convert one media tuple to its public JSON representation.
     *
     * @param mode Tuple.
     * @return JSON tuple.
     */
    json mode_json(const allowed_mode_t &mode) {
      return {{"codec", mode.codec}, {"width", mode.width}, {"height", mode.height}, {"fps", mode.fps}, {"maxBitrateKbps", mode.max_bitrate_kbps}, {"qualification", mode.qualification}, {"qualificationId", mode.qualification_id}};
    }

    /**
     * @brief Convert a profile to its exact documented schema.
     *
     * @param profile Policy.
     * @return JSON profile.
     */
    json profile_json(const profile_t &profile) {
      auto modes = json::array();
      for (const auto &mode : profile.allowed_modes) {
        modes.push_back(mode_json(mode));
      }
      return {{"schemaVersion", profile.schema_version}, {"id", profile.id}, {"revision", profile.revision}, {"capture", profile.capture}, {"encoder", profile.encoder}, {"adapterName", profile.adapter_name}, {"outputId", profile.output_id}, {"requireHardware", profile.require_hardware}, {"allowExperimental", profile.allow_experimental}, {"allowedModes", std::move(modes)}};
    }

    /**
     * @brief Validate a parsed profile object.
     * @details Allowed modes accept integer rates from 1 to 560 fps.
     *
     * @param value Parsed JSON.
     * @return Validated profile.
     */
    profile_t profile_from_json(const json &value) {
      fields(value, {"schemaVersion", "id", "revision", "capture", "encoder", "adapterName", "outputId", "requireHardware", "allowExperimental", "allowedModes"});
      profile_t profile;
      profile.schema_version = integer(value, "schemaVersion", 1, 1);
      profile.id = string(value, "id");
      profile.revision = string(value, "revision");
      profile.capture = string(value, "capture");
      profile.encoder = string(value, "encoder");
      profile.adapter_name = string(value, "adapterName", true);
      profile.output_id = string(value, "outputId", true);
      profile.require_hardware = boolean(value, "requireHardware");
      profile.allow_experimental = value.contains("allowExperimental") && boolean(value, "allowExperimental");
      if (profile.capture != "ddx" || (profile.encoder != "quicksync" && profile.encoder != "nvenc")) {
        throw std::invalid_argument("unsupported capture or encoder");
      }
      const auto &modes = value.at("allowedModes");
      if (!modes.is_array() || modes.empty() || modes.size() > 64) {
        throw std::invalid_argument("expected one to 64 allowed modes");
      }
      std::set<std::tuple<std::string, int, int, int>> unique;
      for (const auto &mode : modes) {
        fields(mode, {"codec", "width", "height", "fps", "maxBitrateKbps", "qualification", "qualificationId"});
        allowed_mode_t parsed;
        parsed.codec = string(mode, "codec");
        parsed.width = integer(mode, "width", 320, 3840);
        parsed.height = integer(mode, "height", 240, 2160);
        parsed.fps = integer(mode, "fps", 1, 560);
        parsed.max_bitrate_kbps = integer(mode, "maxBitrateKbps", 1, 200000);
        parsed.qualification = string(mode, "qualification");
        parsed.qualification_id = string(mode, "qualificationId", true);
        if ((parsed.codec != "hevc" && parsed.codec != "h264") || parsed.width % 2 || parsed.height % 2) {
          throw std::invalid_argument("unsupported codec or 4:2:0 dimensions");
        }
        if ((parsed.qualification != "Experimental" && parsed.qualification != "Verified") || (parsed.qualification == "Verified" && parsed.qualification_id.empty())) {
          throw std::invalid_argument("Verified requires qualification evidence");
        }
        if (!unique.emplace(parsed.codec, parsed.width, parsed.height, parsed.fps).second) {
          throw std::invalid_argument("duplicate media combination");
        }
        profile.allowed_modes.push_back(std::move(parsed));
      }
      return profile;
    }
  }  // namespace

  bool mode_enabled(const profile_t &profile, const allowed_mode_t &mode) {
    return mode.qualification == "Verified" || profile.allow_experimental;
  }

  std::expected<profile_t, std::string> parse_profile(std::string_view text) {
    try {
      return profile_from_json(read_json(text));
    } catch (const std::invalid_argument &error) {
      return std::unexpected(error.what());
    } catch (const json::exception &) {
      return std::unexpected("invalid or missing profile field");
    }
  }

  std::expected<profiles_t, std::string> parse_profiles(std::string_view text) {
    try {
      const auto value = read_json(text);
      fields(value, {"schemaVersion", "activeProfileId", "profiles"});
      integer(value, "schemaVersion", 1, 1);
      profiles_t result;
      result.active_profile_id = string(value, "activeProfileId");
      const auto &profiles = value.at("profiles");
      if (!profiles.is_array() || profiles.empty() || profiles.size() > 32) {
        return std::unexpected("expected one to 32 profiles");
      }
      std::set<std::string> ids;
      for (const auto &item : profiles) {
        auto profile = profile_from_json(item);
        if (!ids.insert(profile.id).second) {
          return std::unexpected("duplicate profile id");
        }
        result.profiles.push_back(std::move(profile));
      }
      if (!ids.contains(result.active_profile_id)) {
        return std::unexpected("active profile does not exist");
      }
      return result;
    } catch (const std::invalid_argument &error) {
      return std::unexpected(error.what());
    } catch (const json::exception &) {
      return std::unexpected("invalid or missing profile collection field");
    }
  }

  std::string serialize_profile(const profile_t &profile) {
    return profile_json(profile).dump(2);
  }

  std::string serialize_profiles(const profiles_t &profiles) {
    auto values = json::array();
    for (const auto &profile : profiles.profiles) {
      values.push_back(profile_json(profile));
    }
    return json {{"schemaVersion", 1}, {"activeProfileId", profiles.active_profile_id}, {"profiles", std::move(values)}}.dump(2);
  }

  std::expected<void, std::string> validate_request(const profile_t &profile, const mode_request_t &request) {
    if (request.bitrate_kbps <= 0) {
      return std::unexpected("invalid requested bitrate");
    }
    for (const auto &mode : profile.allowed_modes) {
      if (mode.codec == request.codec && mode.width == request.width && mode.height == request.height && mode.fps == request.fps) {
        if (!enabled(profile, mode)) {
          return std::unexpected("experimental mode is disabled");
        }
        if (request.bitrate_kbps > mode.max_bitrate_kbps) {
          return std::unexpected("requested bitrate exceeds profile limit");
        }
        return {};
      }
    }
    return std::unexpected("media combination is not allowed; update client host-profile.json");
  }

  std::expected<void, std::string> validate_launch(const profile_t &profile, int width, int height, int fps, bool hdr) {
    if (hdr || width < 0 || height < 0 || fps < 0) {
      return std::unexpected("invalid launch mode; phase one requires SDR");
    }
    for (const auto &mode : profile.allowed_modes) {
      if (enabled(profile, mode) && (!width || width == mode.width) && (!height || height == mode.height) && (!fps || fps == mode.fps)) {
        return {};
      }
    }
    return std::unexpected("launch mode is not allowed; update client host-profile.json");
  }

  std::string export_host_profile(const profile_t &profile, std::string_view host_id) {
    auto modes = json::array();
    for (const auto &mode : profile.allowed_modes) {
      if (enabled(profile, mode)) {
        modes.push_back(mode_json(mode));
      }
    }
    return json {{"schemaVersion", 1}, {"hostId", host_id}, {"profileRevision", profile.revision}, {"allowedModes", std::move(modes)}}.dump(2);
  }
}  // namespace denbar

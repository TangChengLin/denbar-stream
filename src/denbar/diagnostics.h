/**
 * @file src/denbar/diagnostics.h
 * @brief Actual encoder identity validation and credential-free diagnostic snapshots.
 */
#pragma once

// standard includes
#include <cstdint>
#include <optional>

// local includes
#include "profile.h"

namespace denbar {
  /**
   * @brief Observations from created capture/encode devices; unknown values remain empty.
   */
  struct selection_result_t {
    std::string requested_encoder;  ///< Profile request, never copied into actual_encoder.
    std::string actual_encoder;  ///< Encoder family that actually created the session.
    std::string capture_backend;  ///< Capture implementation that was instantiated.
    std::string capture_adapter;  ///< Description queried from the capture device.
    std::string encode_adapter;  ///< Description queried from the encode device.
    std::string output_id;  ///< Actual capture output name, resolved independently of configuration.
    std::string capture_adapter_id;  ///< Runtime adapter identity, such as the DXGI LUID.
    std::string encode_adapter_id;  ///< Runtime identity queried from the encode device.
    bool hardware {};  ///< Successful encoder session used an actual hardware device.
    std::string error;  ///< Credential-free failure reason.
    bool adapter_name_ambiguous {};  ///< Duplicate adapter descriptions require an explicit output.
  };

  /**
   * @brief First stage observations in microseconds since reservation on one server steady clock.
   */
  struct stage_timing_t {
    std::optional<int64_t> negotiated_us;  ///< First complete media request, not network latency.
    std::optional<int64_t> encoder_created_us;  ///< First successful encoder creation, not frame presentation.
    std::optional<int64_t> error_us;  ///< First reported error in this run; absent until observed.
  };

  /**
   * @brief Whitelisted diagnostic information suitable for authenticated management export.
   */
  struct diagnostic_snapshot_t {
    int schema_version {1};  ///< Stable JSON schema version.
    std::string run_id;  ///< Correlates server and client reports, independent of pairing identity.
    std::string profile_revision;  ///< Server policy used for this observation.
    selection_result_t selection;  ///< Actual selection evidence.
    std::optional<mode_request_t> requested_media;  ///< Original RTSP media request before overhead adjustments.
    std::optional<mode_request_t> encoder_configuration;  ///< Successful encoder settings, not measured presentation throughput.
    std::string codec_implementation;  ///< Created codec implementation, for example hevc_qsv.
    std::optional<stage_timing_t> stage_timing;  ///< One run's first event offsets; null before reservation.
    std::string stage;  ///< Latest pipeline stage observed for this run.
    std::string error;  ///< Latest credential-free error.
  };

  /**
   * @brief Reject fallback or unobserved device identity for every enabled Denbar policy.
   * @param profile Authoritative policy; output_id must be normalized to the platform output name.
   * @param selection Actual created devices and encoder evidence.
   * @param mapped_output Optional platform-resolved output; an empty resolution must not erase a nonempty request.
   * @return Success or an explicit failure, including when require_hardware is false.
   */
  std::expected<void, std::string> validate_selection(const profile_t &profile, const selection_result_t &selection, std::optional<std::string_view> mapped_output = std::nullopt);
  /**
   * @brief Serialize a typed diagnostic allowlist without credentials or unmeasured rates.
   *
   * @param snapshot Observations.
   * @return JSON document.
   */
  std::string serialize_diagnostics(const diagnostic_snapshot_t &snapshot);
}  // namespace denbar

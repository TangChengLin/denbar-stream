/**
 * @file src/denbar/diagnostics.cpp
 * @brief Verify observed devices and serialize explicit, bounded diagnostic fields.
 */

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "diagnostics.h"

namespace denbar {
  /**
   * @brief Read immutable source provenance from the generated build translation unit.
   * @return Build fingerprint JSON, with unavailable fields explicitly null.
   */
  std::string build_info_json();

  std::expected<void, std::string> validate_selection(const profile_t &profile, const selection_result_t &selection, std::optional<std::string_view> mapped_output) {
    if (!selection.error.empty()) {
      return std::unexpected(selection.error);
    }
    if (selection.actual_encoder != profile.encoder) {
      return std::unexpected("actual encoder does not match profile; fallback refused");
    }
    if (!selection.hardware) {
      return std::unexpected("hardware encoder session was not established");
    }
    if (selection.capture_backend != profile.capture) {
      return std::unexpected("actual capture backend does not match profile");
    }
    if (selection.capture_adapter.empty() || selection.encode_adapter.empty() || selection.capture_adapter_id.empty() || selection.encode_adapter_id.empty() || selection.output_id.empty()) {
      return std::unexpected("actual capture or encode device identity is unavailable");
    }
    if (selection.capture_adapter_id != selection.encode_adapter_id) {
      return std::unexpected("capture and encode adapters differ");
    }
    if (!profile.adapter_name.empty() && (profile.adapter_name != selection.capture_adapter || profile.adapter_name != selection.encode_adapter)) {
      return std::unexpected("actual adapter does not match profile");
    }
    if (!profile.adapter_name.empty() && profile.output_id.empty() && selection.adapter_name_ambiguous) {
      return std::unexpected("adapter description is ambiguous; select an explicit output");
    }
    if (!profile.output_id.empty() && mapped_output && mapped_output->empty()) {
      return std::unexpected("requested output could not be resolved; automatic display selection refused");
    }
    if (!profile.output_id.empty() && mapped_output.value_or(profile.output_id) != selection.output_id) {
      return std::unexpected("actual output does not match profile");
    }
    return {};
  }

  std::string serialize_diagnostics(const diagnostic_snapshot_t &snapshot) {
    using json = nlohmann::json;
    const auto &selection = snapshot.selection;
    const auto offset = [](const std::optional<int64_t> &value) -> json {
      return value ? json(*value) : json(nullptr);
    };
    json timing = nullptr;
    if (snapshot.stage_timing) {
      timing = {{"clockDomain", "server-steady"}, {"reservedUs", 0}, {"negotiatedUs", offset(snapshot.stage_timing->negotiated_us)}, {"encoderCreatedUs", offset(snapshot.stage_timing->encoder_created_us)}, {"errorUs", offset(snapshot.stage_timing->error_us)}};
    }
    const auto media = [](const std::optional<mode_request_t> &value) -> json {
      if (!value) {
        return nullptr;
      }
      return {{"codec", value->codec}, {"width", value->width}, {"height", value->height}, {"targetFps", value->fps}, {"bitrateKbps", value->bitrate_kbps}};
    };
    return json {{"build", json::parse(build_info_json())}, {"schemaVersion", snapshot.schema_version}, {"runId", snapshot.run_id}, {"profileRevision", snapshot.profile_revision}, {"selection", {{"requestedEncoder", selection.requested_encoder}, {"actualEncoder", selection.actual_encoder}, {"captureBackend", selection.capture_backend}, {"captureAdapter", selection.capture_adapter}, {"encodeAdapter", selection.encode_adapter}, {"outputId", selection.output_id}, {"captureAdapterId", selection.capture_adapter_id}, {"encodeAdapterId", selection.encode_adapter_id}, {"hardware", selection.hardware}, {"error", selection.error}}}, {"requestedMedia", media(snapshot.requested_media)}, {"encoderConfiguration", media(snapshot.encoder_configuration)}, {"codecImplementation", snapshot.codec_implementation}, {"stageTiming", timing}, {"stage", snapshot.stage}, {"error", snapshot.error}}.dump(2);
  }
}  // namespace denbar

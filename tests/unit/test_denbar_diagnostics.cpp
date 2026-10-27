/**
 * @file tests/unit/test_denbar_diagnostics.cpp
 * @brief Ensure requested hardware labels never substitute for actual device evidence.
 */

// test includes
#include "../tests_common.h"

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include <src/denbar/diagnostics.h>

namespace {
  /**
   * @brief Create a strict hardware policy.
   *
   * @return Requested adapter and output.
   */
  denbar::profile_t policy() {
    denbar::profile_t profile;
    profile.encoder = "quicksync";
    profile.capture = "ddx";
    profile.adapter_name = "Intel UHD 730";
    profile.output_id = "DISPLAY1";
    return profile;
  }

  /**
   * @brief Create independent successful device observations.
   *
   * @return Actual selection.
   */
  denbar::selection_result_t observed() {
    return {"quicksync", "quicksync", "ddx", "Intel UHD 730", "Intel UHD 730", "DISPLAY1", "luid-1", "luid-1", true, ""};
  }
}  // namespace

TEST(DenbarDiagnostics, RejectsFallbackInsteadOfRelabellingRequestedEncoder) {
  auto profile = policy();
  auto actual = observed();
  EXPECT_TRUE(denbar::validate_selection(profile, actual));
  profile.encoder = "nvenc";
  actual.requested_encoder = "nvenc";
  EXPECT_FALSE(denbar::validate_selection(profile, actual));
  actual.actual_encoder = "software";
  EXPECT_FALSE(denbar::validate_selection(profile, actual));
  EXPECT_EQ(actual.actual_encoder, "software");
  EXPECT_EQ(actual.requested_encoder, "nvenc");
  actual.actual_encoder = "nvenc";
  EXPECT_TRUE(denbar::validate_selection(profile, actual));
}

TEST(DenbarDiagnostics, NeverAllowsSoftwareOrUnknownEvidenceEvenWhenHardwareFlagIsOff) {
  auto profile = policy();
  profile.require_hardware = false;
  auto actual = observed();
  actual.hardware = false;
  EXPECT_FALSE(denbar::validate_selection(profile, actual));
  actual.hardware = true;
  for (auto member : {&denbar::selection_result_t::actual_encoder, &denbar::selection_result_t::capture_adapter, &denbar::selection_result_t::encode_adapter, &denbar::selection_result_t::capture_adapter_id, &denbar::selection_result_t::encode_adapter_id, &denbar::selection_result_t::output_id}) {
    actual = observed();
    actual.*member = "";
    EXPECT_FALSE(denbar::validate_selection(profile, actual));
  }
  actual = observed();
  actual.error = "encoder initialization failed";
  EXPECT_FALSE(denbar::validate_selection(profile, actual));
}

TEST(DenbarDiagnostics, ChecksActualCaptureEncodeOutputAndRuntimeAdapterIdentity) {
  auto profile = policy();
  for (auto member : {&denbar::selection_result_t::capture_backend, &denbar::selection_result_t::capture_adapter, &denbar::selection_result_t::encode_adapter, &denbar::selection_result_t::encode_adapter_id, &denbar::selection_result_t::output_id}) {
    auto actual = observed();
    actual.*member = "other";
    EXPECT_FALSE(denbar::validate_selection(profile, actual));
  }
  profile.adapter_name.clear();
  profile.output_id.clear();
  EXPECT_TRUE(denbar::validate_selection(profile, observed()));
}

TEST(DenbarDiagnostics, DuplicateAdapterDescriptionsRequireAnExplicitOutput) {
  auto profile = policy();
  auto actual = observed();
  actual.adapter_name_ambiguous = true;
  EXPECT_TRUE(denbar::validate_selection(profile, actual));
  profile.output_id.clear();
  EXPECT_FALSE(denbar::validate_selection(profile, actual));
  actual.adapter_name_ambiguous = false;
  EXPECT_TRUE(denbar::validate_selection(profile, actual));
}

TEST(DenbarDiagnostics, UnresolvedRequestedOutputNeverBecomesAutomaticSelection) {
  auto profile = policy();
  auto actual = observed();
  EXPECT_FALSE(denbar::validate_selection(profile, actual, ""));
  profile.output_id = "display-device-guid";
  EXPECT_TRUE(denbar::validate_selection(profile, actual, "DISPLAY1"));
  EXPECT_FALSE(denbar::validate_selection(profile, actual, "DISPLAY2"));
  profile.output_id.clear();
  EXPECT_TRUE(denbar::validate_selection(profile, actual, ""));
}

TEST(DenbarDiagnostics, SerializesTypedEvidenceAndLeavesUnmeasuredMediaUnknown) {
  denbar::diagnostic_snapshot_t snapshot;
  snapshot.run_id = "shared-run";
  snapshot.profile_revision = "revision";
  snapshot.selection = observed();
  snapshot.stage = "probe";
  auto json = nlohmann::json::parse(denbar::serialize_diagnostics(snapshot));
  EXPECT_EQ(json["schemaVersion"], 1);
  EXPECT_EQ(json["build"]["sourceCommit"].get<std::string>().size(), 40u);
  EXPECT_EQ(json["build"]["dependenciesSha256"].get<std::string>().size(), 64u);
  EXPECT_TRUE(json["build"]["sourceDirty"].is_boolean());
  EXPECT_EQ(json["runId"], "shared-run");
  EXPECT_EQ(json["selection"]["captureAdapterId"], "luid-1");
  EXPECT_EQ(json["selection"]["actualEncoder"], "quicksync");
  EXPECT_TRUE(json.contains("requestedMedia"));
  EXPECT_TRUE(json["requestedMedia"].is_null());
  EXPECT_TRUE(json["encoderConfiguration"].is_null());
  EXPECT_FALSE(json.contains("password"));
  EXPECT_FALSE(json.contains("certificate"));
  EXPECT_FALSE(json.contains("pin"));
  EXPECT_FALSE(json.contains("presentedFps"));
}

TEST(DenbarDiagnostics, SeparatesOriginalRequestFromSuccessfulEncoderConfiguration) {
  denbar::diagnostic_snapshot_t snapshot;
  snapshot.requested_media = denbar::mode_request_t {"hevc", 1920, 1080, 60, 40000};
  snapshot.encoder_configuration = denbar::mode_request_t {"hevc", 1920, 1080, 60, 32000};
  snapshot.codec_implementation = "hevc_qsv";
  snapshot.selection.requested_encoder = "nvenc";
  snapshot.selection.actual_encoder = "quicksync";
  auto json = nlohmann::json::parse(denbar::serialize_diagnostics(snapshot));
  EXPECT_EQ(json["requestedMedia"]["bitrateKbps"], 40000);
  EXPECT_EQ(json["encoderConfiguration"]["bitrateKbps"], 32000);
  EXPECT_EQ(json["encoderConfiguration"]["targetFps"], 60);
  EXPECT_EQ(json["codecImplementation"], "hevc_qsv");
  EXPECT_EQ(json["selection"]["requestedEncoder"], "nvenc");
  EXPECT_EQ(json["selection"]["actualEncoder"], "quicksync");
}

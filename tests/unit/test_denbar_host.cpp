/**
 * @file tests/unit/test_denbar_host.cpp
 * @brief Verify profile authority and readiness against durable configuration state.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <filesystem>
#include <fstream>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include <src/denbar/host.h>

/**
 * @brief Host runtime test with isolated policy files and an observable restart boundary.
 */
class DenbarHost: public BaseTest {
protected:
  std::filesystem::path directory;  ///< Test-owned directory.
  std::filesystem::path path;  ///< Test-owned profile path.
  denbar::admission_gate gate;  ///< Local admission authority.
  int restarts {};  ///< Count of requests to the injected restart callback.
  std::string candidate;  ///< Candidate profile input.
  std::string original;  ///< Original collection bytes.
  std::shared_ptr<denbar::host_runtime> previous_runtime;  ///< Restore the process registry after each test.

  /**
   * @brief Create a valid experimental policy and isolated runtime root.
   */
  void SetUp() override {
    BaseTest::SetUp();
    previous_runtime = denbar::get_host_runtime();
    directory = std::filesystem::temp_directory_path() / ("sunshine-denbar-host-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    path = directory / "denbar-profiles.json";
    candidate = R"({"schemaVersion":1,"id":"lab","revision":"old","capture":"ddx","encoder":"quicksync","adapterName":"actual adapter","outputId":"actual output","requireHardware":true,"allowExperimental":true,"allowedModes":[{"codec":"hevc","width":1920,"height":1080,"fps":60,"maxBitrateKbps":40000,"qualification":"Experimental","qualificationId":""}]})";
    original = nlohmann::json {{"schemaVersion", 1}, {"activeProfileId", "lab"}, {"profiles", {nlohmann::json::parse(candidate)}}}.dump(2);
    std::ofstream(path) << original;
  }

  /**
   * @brief Restore the global owner before deleting only test-owned files.
   */
  void TearDown() override {
    denbar::set_host_runtime(previous_runtime);
    std::filesystem::remove_all(directory);
    BaseTest::TearDown();
  }

  /**
   * @brief Notify all real startup prerequisites.
   *
   * @param host Runtime being started.
   */
  void all_ready(denbar::host_runtime &host) {
    for (const auto component : {denbar::ready_component_e::video, denbar::ready_component_e::http, denbar::ready_component_e::https, denbar::ready_component_e::rtsp, denbar::ready_component_e::management}) {
      host.ready(component);
    }
  }

  /**
   * @brief Read exact current policy bytes independently.
   *
   * @return File contents.
   */
  std::string bytes() {
    std::ifstream input(path);
    return {std::istreambuf_iterator<char>(input), {}};
  }
};

TEST_F(DenbarHost, StageTimingsUseOneRunClockAndIgnoreRepeatedOrStaleCallbacks) {
  denbar::host_runtime host(path, gate, []() {
  });
  host.initialize();
  host.record_error("startup", "probe failed");
  EXPECT_TRUE(nlohmann::json::parse(host.diagnostics_json())["stageTiming"].is_null());
  const auto first = host.begin_run();
  const auto reserved = nlohmann::json::parse(host.diagnostics_json())["stageTiming"];
  EXPECT_EQ(reserved["clockDomain"], "server-steady");
  EXPECT_EQ(reserved["reservedUs"], 0);
  EXPECT_TRUE(reserved["negotiatedUs"].is_null());
  const denbar::mode_request_t media {"hevc", 1920, 1080, 60, 20000};
  host.record_request(media, first);
  host.record_encoder(media, "hevc_qsv", first);
  host.record_error("transport", "closed", first);
  const auto observed = nlohmann::json::parse(host.diagnostics_json())["stageTiming"];
  EXPECT_GE(observed["negotiatedUs"].get<int64_t>(), 0);
  EXPECT_GE(observed["encoderCreatedUs"].get<int64_t>(), observed["negotiatedUs"].get<int64_t>());
  EXPECT_GE(observed["errorUs"].get<int64_t>(), observed["encoderCreatedUs"].get<int64_t>());
  host.record_request(media, first);
  host.record_encoder(media, "hevc_qsv", first);
  host.record_error("transport", "closed again", first);
  EXPECT_EQ(nlohmann::json::parse(host.diagnostics_json())["stageTiming"], observed);
  host.begin_run();
  host.record_request(media, first);
  host.record_encoder(media, "hevc_qsv", first);
  host.record_error("transport", "stale", first);
  EXPECT_EQ(nlohmann::json::parse(host.diagnostics_json())["stageTiming"], reserved);
}

TEST_F(DenbarHost, AllActualListenersAndEncoderMustBeReadyBeforeOpeningAdmission) {
  denbar::host_runtime host(path, gate, [&]() {
    ++restarts;
  });
  ASSERT_NE(host.initialize().active, nullptr);
  EXPECT_FALSE(gate.reserve("client"));
  for (const auto component : {denbar::ready_component_e::http, denbar::ready_component_e::https, denbar::ready_component_e::rtsp, denbar::ready_component_e::management}) {
    host.ready(component);
  }
  host.ready(denbar::ready_component_e::http);
  EXPECT_FALSE(gate.reserve("client"));
  EXPECT_FALSE(host.apply(candidate, "old"));
  host.ready(denbar::ready_component_e::video);
  const auto token = gate.reserve("client");
  ASSERT_TRUE(token);
  all_ready(host);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::reserved);
  EXPECT_EQ(restarts, 0);
}

TEST_F(DenbarHost, ApplyingGeneratesFreshRevisionAndNeverChangesRunningProfile) {
  denbar::host_runtime host(path, gate, [&]() {
    ++restarts;
  });
  ASSERT_NE(host.initialize().active, nullptr);
  all_ready(host);
  EXPECT_FALSE(host.apply(candidate, "stale"));
  EXPECT_EQ(nlohmann::json::parse(host.management_json()).value("canApply", false), true);
  EXPECT_EQ(bytes(), original);
  const auto applied = host.apply(candidate, "old");
  ASSERT_TRUE(applied);
  EXPECT_NE(*applied, "old");
  ASSERT_NE(host.active_profile(), nullptr);
  EXPECT_EQ(host.active_profile()->revision, "old");
  EXPECT_TRUE(host.profile_status().restart_pending);
  EXPECT_FALSE(gate.reserve("client"));
  all_ready(host);
  EXPECT_FALSE(gate.reserve("client"));
  EXPECT_EQ(restarts, 0);
  host.request_restart();
  host.request_restart();
  EXPECT_EQ(restarts, 1);
}

TEST_F(DenbarHost, CandidateEncoderFailureRestoresOldBytesBeforeOneRestart) {
  {
    denbar::host_runtime host(path, gate, [&]() {
      ++restarts;
    });
    host.initialize();
    all_ready(host);
    ASSERT_TRUE(host.apply(candidate, "old"));
  }
  {
    denbar::host_runtime restarted(path, gate, [&]() {
      ++restarts;
    });
    ASSERT_TRUE(restarted.initialize().restart_pending);
    restarted.startup_failed("hardware encoder unavailable");
    EXPECT_EQ(bytes(), original);
    EXPECT_EQ(restarts, 1);
    EXPECT_FALSE(gate.reserve("client"));
    all_ready(restarted);
    EXPECT_FALSE(gate.reserve("client"));
  }
  denbar::host_runtime recovered(path, gate, [&]() {
    ++restarts;
  });
  EXPECT_EQ(recovered.initialize().error, "hardware encoder unavailable");
  all_ready(recovered);
  EXPECT_TRUE(gate.reserve("client"));
}

TEST_F(DenbarHost, CorrelatedDiagnosticsPreserveRequestedAndActualEvidenceSeparately) {
  denbar::host_runtime host(path, gate, []() {
  });
  host.initialize();
  denbar::selection_result_t selection;
  selection.requested_encoder = "quicksync";
  selection.actual_encoder = "software";
  selection.error = "fallback refused";
  host.record_selection(selection);
  const auto first = host.begin_run();
  const auto second = host.begin_run();
  EXPECT_EQ(first.size(), 32u);
  EXPECT_EQ(second.size(), 32u);
  EXPECT_EQ(second.find_first_not_of("0123456789ABCDEFabcdef"), std::string::npos);
  EXPECT_NE(first, second);
  host.record_request({"hevc", 1920, 1080, 60, 40000});
  host.record_encoder({"hevc", 1920, 1080, 60, 30000}, "hevc_qsv");
  host.record_error("encode", "actual session failed");
  host.record_request({"h264", 640, 480, 30, 1000}, first);
  host.record_encoder({"h264", 640, 480, 30, 1000}, "stale", first);
  host.record_error("stale", "old connection", first);
  auto json = nlohmann::json::parse(host.diagnostics_json());
  EXPECT_EQ(json["runId"], second);
  EXPECT_EQ(json["profileRevision"], "old");
  EXPECT_EQ(json["requestedMedia"]["bitrateKbps"], 40000);
  EXPECT_EQ(json["encoderConfiguration"]["bitrateKbps"], 30000);
  EXPECT_EQ(json["selection"]["actualEncoder"], "software");
  EXPECT_EQ(json["error"], "actual session failed");
  json = nlohmann::json::parse(host.management_json());
  EXPECT_EQ(json["activeProfile"]["revision"], "old");
  EXPECT_EQ(json["selection"]["requestedEncoder"], "quicksync");
  EXPECT_EQ(json["selection"]["actualEncoder"], "software");
  EXPECT_TRUE(json["busy"].get<bool>());
}

TEST_F(DenbarHost, RegistryRetainsLifetimeAndAbsentPolicyPreservesUpstreamConfiguration) {
  denbar::set_host_runtime(nullptr);
  EXPECT_EQ(denbar::active_profile(), nullptr);
  auto host = std::make_shared<denbar::host_runtime>(path, gate, []() {
  });
  host->initialize();
  denbar::set_host_runtime(host);
  EXPECT_EQ(denbar::get_host_runtime(), host);
  ASSERT_NE(denbar::active_profile(), nullptr);
  EXPECT_EQ(denbar::active_profile()->revision, "old");
  denbar::set_host_runtime(nullptr);
  EXPECT_NE(host->active_profile(), nullptr);
}

TEST_F(DenbarHost, ProfileOverridesOnlySupportedVideoKeysAfterOrdinaryConfiguration) {
  auto profile = denbar::parse_profile(candidate);
  ASSERT_TRUE(profile);
  auto video = config::video;
  video.capture = "wgc";
  video.encoder = "software";
  video.adapter_name = "wrong";
  video.output_name = "wrong";
  video.hevc_mode = 3;
  video.av1_mode = 3;
  const auto old_qp = video.qp;
  denbar::overlay_profile(video, *profile);
  EXPECT_EQ(video.capture, "ddx");
  EXPECT_EQ(video.encoder, "quicksync");
  EXPECT_EQ(video.adapter_name, "actual adapter");
  EXPECT_EQ(video.output_name, "actual output");
  EXPECT_EQ(video.hevc_mode, 2);
  EXPECT_EQ(video.av1_mode, 1);
  EXPECT_EQ(video.qp, old_qp);
  for (auto name : {"capture", "encoder", "adapter_name", "output_name", "hevc_mode", "av1_mode"}) {
    EXPECT_TRUE(denbar::profile_manages_key(name));
  }
  for (auto name : {"port", "file_state", "credentials_file", "locale"}) {
    EXPECT_FALSE(denbar::profile_manages_key(name));
  }
  profile->allowed_modes[0].codec = "h264";
  denbar::overlay_profile(video, *profile);
  EXPECT_EQ(video.hevc_mode, 1);
}

TEST_F(DenbarHost, FailureToCommitReadyCandidateRollsBackBeforeRestart) {
  {
    denbar::host_runtime host(path, gate, []() {
    });
    host.initialize();
    all_ready(host);
    ASSERT_TRUE(host.apply(candidate, "old"));
  }
  denbar::host_runtime restarted(path, gate, [&]() {
    ++restarts;
  },
                                 [](const auto &target, const auto &bytes) -> std::expected<void, std::string> {
                                   if (target.extension() == ".journal" && bytes && nlohmann::json::parse(*bytes)["phase"] == "committed") {
                                     return std::unexpected("commit marker write failed");
                                   }
                                   return denbar::write_profile_file(target, bytes);
                                 });
  ASSERT_TRUE(restarted.initialize().restart_pending);
  all_ready(restarted);
  EXPECT_EQ(bytes(), original);
  EXPECT_EQ(restarts, 1);
  EXPECT_TRUE(restarted.profile_status().blocked);
  EXPECT_FALSE(gate.reserve("client"));
  all_ready(restarted);
  EXPECT_EQ(restarts, 1);
}

TEST_F(DenbarHost, OutsideEditDuringCandidateReadinessIsNeverOverwrittenByRollback) {
  {
    denbar::host_runtime host(path, gate, []() {
    });
    host.initialize();
    all_ready(host);
    ASSERT_TRUE(host.apply(candidate, "old"));
  }
  denbar::host_runtime restarted(path, gate, [&]() {
    ++restarts;
  });
  ASSERT_TRUE(restarted.initialize().restart_pending);
  std::ofstream(path) << "outside edit";
  all_ready(restarted);
  EXPECT_EQ(bytes(), "outside edit");
  EXPECT_EQ(restarts, 0);
  EXPECT_TRUE(restarted.profile_status().blocked);
  EXPECT_FALSE(gate.reserve("client"));
}

TEST_F(DenbarHost, FailedCandidateDoesNotPoisonTheNextSuccessfulApply) {
  {
    denbar::host_runtime host(path, gate, []() {
    });
    host.initialize();
    all_ready(host);
    ASSERT_TRUE(host.apply(candidate, "old"));
  }
  {
    denbar::host_runtime failed(path, gate, []() {
    });
    failed.initialize();
    failed.startup_failed("old hardware failure");
  }
  {
    denbar::host_runtime restored(path, gate, []() {
    });
    restored.initialize();
    all_ready(restored);
    ASSERT_TRUE(restored.apply(candidate, "old"));
  }
  denbar::host_runtime corrected(path, gate, []() {
  });
  ASSERT_TRUE(corrected.initialize().restart_pending);
  EXPECT_EQ(nlohmann::json::parse(corrected.management_json())["error"], "");
  all_ready(corrected);
  EXPECT_EQ(nlohmann::json::parse(corrected.management_json())["error"], "");
  EXPECT_FALSE(corrected.profile_status().restart_pending);
}

TEST_F(DenbarHost, DisabledExperimentalCodecDoesNotBecomeAStartupRequirement) {
  auto profile = *denbar::parse_profile(candidate);
  auto h264 = profile.allowed_modes.front();
  h264.codec = "h264";
  h264.qualification = "Verified";
  h264.qualification_id = "evidence-h264";
  profile.allowed_modes.push_back(h264);
  profile.allow_experimental = false;
  auto video = config::video;
  denbar::overlay_profile(video, profile);
  EXPECT_EQ(video.hevc_mode, 1);
}

TEST_F(DenbarHost, OrdinaryRestartWaitsForIdleAndKeepsAdmissionClosedUntilTeardown) {
  {
    denbar::host_runtime host(path, gate, [&] {
      ++restarts;
    });
    host.initialize();
    all_ready(host);
    const auto token = gate.reserve("client");
    ASSERT_TRUE(token);
    EXPECT_FALSE(host.prepare_restart());
    EXPECT_EQ(restarts, 0);
    gate.release(*token);
    EXPECT_TRUE(host.prepare_restart());
    EXPECT_FALSE(gate.reserve("late-client"));
    EXPECT_FALSE(host.prepare_restart());
    host.request_restart();
    host.request_restart();
    EXPECT_EQ(restarts, 1);
    EXPECT_FALSE(gate.reserve("late-client"));
  }
  EXPECT_TRUE(gate.reserve("new-process"));
}

TEST_F(DenbarHost, UnavailableOrThrowingRestartNeverClaimsACompletedApply) {
  {
    denbar::host_runtime host(path, gate, {});
    host.initialize();
    EXPECT_EQ(host.initialize().active->revision, "old");
    all_ready(host);
    EXPECT_FALSE(host.prepare_restart());
    EXPECT_FALSE(host.apply(candidate, "old"));
    EXPECT_EQ(bytes(), original);
  }
  denbar::host_runtime host(path, gate, [] {
    throw std::runtime_error("restart unavailable");
  });
  host.initialize();
  all_ready(host);
  host.request_restart();
  EXPECT_EQ(nlohmann::json::parse(host.diagnostics_json())["stage"], "restart_failed");
}

TEST_F(DenbarHost, CommittedHardwareFailureAllowsRepairButNotTransportAdmission) {
  denbar::host_runtime host(path, gate, [] {
  });
  host.initialize();
  host.startup_failed("hardware removed");
  host.startup_failed("duplicate callback");
  EXPECT_FALSE(gate.reserve("client"));
  EXPECT_TRUE(host.profile_status().can_apply);
  EXPECT_EQ(nlohmann::json::parse(host.diagnostics_json())["error"], "hardware removed");
  ASSERT_TRUE(host.apply(candidate, "old"));
}

TEST_F(DenbarHost, OldEncoderSelectionCannotOverwriteTheNextRun) {
  denbar::host_runtime host(path, gate, [] {
  });
  host.initialize();
  const auto old = host.begin_run();
  host.begin_run();
  denbar::selection_result_t selection;
  selection.actual_encoder = "stale";
  host.record_selection(selection, old);
  EXPECT_NE(nlohmann::json::parse(host.diagnostics_json())["selection"]["actualEncoder"], "stale");
}

/**
 * @file tests/unit/test_denbar_profile_store.cpp
 * @brief Verify recoverable configuration with real temporary files and injected filesystem failures.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <atomic>
#include <filesystem>
#include <fstream>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include <src/denbar/profile_store.h>

namespace {
  /**
   * @brief Create a candidate without hardware qualification claims.
   *
   * @return Profile JSON.
   */
  std::string candidate_profile() {
    return R"({"schemaVersion":1,"id":"lab","revision":"old","capture":"ddx","encoder":"quicksync","adapterName":"","outputId":"","requireHardware":true,"allowExperimental":true,"allowedModes":[{"codec":"hevc","width":1920,"height":1080,"fps":60,"maxBitrateKbps":40000,"qualification":"Experimental","qualificationId":""}]})";
  }

  /**
   * @brief Read bytes independently from the production store.
   *
   * @param path Test file.
   * @return Exact bytes.
   */
  std::string read_bytes(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
  }

  /**
   * @brief Seed bytes independently from the production writer.
   *
   * @param path Test file.
   * @param text Fixture bytes.
   */
  void seed(const std::filesystem::path &path, const std::string &text) {
    std::ofstream output(path, std::ios::binary);
    output << text;
  }
}  // namespace

/**
 * @brief Each transaction test owns a unique temporary configuration directory.
 */
class DenbarProfileStore: public BaseTest {
protected:
  std::filesystem::path directory;  ///< Test-owned directory only.
  std::filesystem::path path;  ///< Policy destination inside the test directory.
  denbar::admission_gate gate;  ///< Independent host admission authority.
  std::string original;  ///< Deliberately formatted original bytes for exact recovery assertions.

  /**
   * @brief Seed a valid policy and unrelated credential files.
   */
  void SetUp() override {
    BaseTest::SetUp();
    static std::atomic<unsigned> sequence {};
    directory = std::filesystem::temp_directory_path() / ("sunshine-denbar-store-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(sequence++));
    std::filesystem::create_directories(directory);
    path = directory / "denbar-profiles.json";
    original = "\n" + nlohmann::json {{"schemaVersion", 1}, {"activeProfileId", "lab"}, {"profiles", {nlohmann::json::parse(candidate_profile())}}}.dump(4) + "\n";
    seed(path, original);
    seed(directory / "sunshine.conf", "# keep user settings\nport = 50000\n");
    seed(directory / "sunshine_state.json", "test-pairing-and-credentials\n");
  }

  /**
   * @brief Verify unrelated bytes and remove only the test-owned directory.
   */
  void TearDown() override {
    EXPECT_EQ(read_bytes(directory / "sunshine.conf"), "# keep user settings\nport = 50000\n");
    EXPECT_EQ(read_bytes(directory / "sunshine_state.json"), "test-pairing-and-credentials\n");
    std::filesystem::remove_all(directory);
    BaseTest::TearDown();
  }
};

TEST_F(DenbarProfileStore, ValidatesRevisionAndIdleOwnershipBeforeAnyWrite) {
  denbar::profile_store store(path, gate);
  const auto state = store.recover();
  ASSERT_NE(state.active, nullptr);
  EXPECT_EQ(state.active->revision, "old");
  ASSERT_TRUE(store.confirm_startup());
  EXPECT_FALSE(store.stage("{}", "old", "new"));
  EXPECT_FALSE(store.stage(candidate_profile(), "stale", "new"));
  EXPECT_FALSE(store.stage(candidate_profile(), "old", "old"));
  auto transport = gate.reserve("client");
  ASSERT_TRUE(transport);
  EXPECT_FALSE(store.stage(candidate_profile(), "old", "new"));
  EXPECT_EQ(read_bytes(path), original);
  EXPECT_FALSE(std::filesystem::exists(path.string() + ".journal"));
}

TEST_F(DenbarProfileStore, InvalidPrivateJournalsRemainUntouchedAndBlockAdmission) {
  auto candidate = nlohmann::json::parse(original);
  candidate["profiles"][0]["revision"] = "new";
  const auto base = nlohmann::json {{"schemaVersion", 1}, {"phase", "prepared"}, {"previous", original}, {"candidate", candidate.dump()}, {"error", ""}};
  for (int scenario = 0; scenario < 5; ++scenario) {
    auto record = base;
    if (scenario == 0) {
      record["schemaVersion"] = 2;
    }
    if (scenario == 1) {
      record["previous"] = nlohmann::json::object();
    }
    if (scenario == 2) {
      record["candidate"] = "invalid profile";
    }
    if (scenario == 3) {
      record["phase"] = "unknown";
    }
    if (scenario == 4) {
      record["phase"] = "committed";
    }
    const auto journal = record.dump();
    seed(path.string() + ".journal", journal);
    denbar::profile_store store(path, gate);
    EXPECT_TRUE(store.recover().blocked) << scenario;
    EXPECT_FALSE(store.stage(candidate_profile(), "old", "new"));
    EXPECT_FALSE(gate.reserve("client"));
    EXPECT_EQ(read_bytes(path), original);
    EXPECT_EQ(read_bytes(path.string() + ".journal"), journal);
  }
}

TEST_F(DenbarProfileStore, InvalidPolicyAndOccupiedStartupNeverOpenAdmission) {
  {
    denbar::profile_store store(path, gate);
    EXPECT_FALSE(store.stage(candidate_profile(), "old", "new"));
    store.block_startup("not initialized");
    const auto owner = gate.reserve("existing-stream");
    ASSERT_TRUE(owner);
    EXPECT_TRUE(store.recover().blocked);
    EXPECT_EQ(gate.state(), denbar::admission_state_e::reserved);
    gate.release(*owner);
  }
  seed(path, "invalid profile");
  {
    denbar::profile_store store(path, gate);
    EXPECT_TRUE(store.recover().blocked);
    EXPECT_EQ(read_bytes(path), "invalid profile");
  }
  std::filesystem::remove(path);
  std::filesystem::create_directory(path);
  denbar::profile_store store(path, gate);
  EXPECT_TRUE(store.recover().blocked);
  EXPECT_TRUE(std::filesystem::is_directory(path));
}

TEST_F(DenbarProfileStore, StagingDoesNotHotApplyAndBlocksNewTransportsUntilConfirmedStartup) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
    ASSERT_NE(store.status().active, nullptr);
    EXPECT_EQ(store.status().active->revision, "old");
    EXPECT_TRUE(store.status().restart_pending);
    EXPECT_EQ(store.status().pending_revision, "new");
    EXPECT_FALSE(gate.reserve("client"));
    EXPECT_FALSE(store.stage(candidate_profile(), "old", "second"));
    EXPECT_FALSE(store.confirm_startup());
  }
  denbar::profile_store restarted(path, gate);
  const auto state = restarted.recover();
  ASSERT_NE(state.active, nullptr);
  EXPECT_EQ(state.active->revision, "new");
  EXPECT_TRUE(state.restart_pending);
  EXPECT_FALSE(gate.reserve("client"));
  ASSERT_TRUE(restarted.confirm_startup());
  EXPECT_FALSE(restarted.status().restart_pending);
  EXPECT_TRUE(gate.reserve("client"));
}

TEST_F(DenbarProfileStore, FailedCandidateStartupRestoresExactOldBytesOnNextStart) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
  }
  {
    denbar::profile_store crashing(path, gate);
    ASSERT_TRUE(crashing.recover().restart_pending);
  }
  denbar::profile_store recovered(path, gate);
  const auto state = recovered.recover();
  ASSERT_NE(state.active, nullptr);
  EXPECT_EQ(state.active->revision, "old");
  EXPECT_FALSE(state.error.empty());
  EXPECT_EQ(read_bytes(path), original);
  ASSERT_TRUE(recovered.confirm_startup());
  EXPECT_TRUE(gate.reserve("client"));
}

TEST_F(DenbarProfileStore, ExplicitRollbackPersistsErrorAndRequiresCleanRestart) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
  }
  {
    denbar::profile_store restarted(path, gate);
    restarted.recover();
    ASSERT_TRUE(restarted.rollback("requested hardware encoder unavailable"));
    EXPECT_EQ(read_bytes(path), original);
    EXPECT_TRUE(restarted.status().blocked);
    EXPECT_FALSE(gate.reserve("client"));
  }
  denbar::profile_store recovered(path, gate);
  EXPECT_EQ(recovered.recover().error, "requested hardware encoder unavailable");
  EXPECT_TRUE(recovered.confirm_startup());
}

TEST_F(DenbarProfileStore, WriteAndReplaceFailuresPreserveOldPolicyAndReleaseAdmission) {
  for (int fail_at : {1, 2}) {
    int writes = 0;
    denbar::profile_store store(path, gate, [&](const auto &target, const auto &bytes) -> std::expected<void, std::string> {
      if (++writes == fail_at) {
        return std::unexpected("injected write or rename failure");
      }
      return denbar::write_profile_file(target, bytes);
    });
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    EXPECT_FALSE(store.stage(candidate_profile(), "old", "new"));
    EXPECT_EQ(read_bytes(path), original);
    const auto transport = gate.reserve("retry");
    ASSERT_TRUE(transport);
    gate.release(*transport);
  }
}

TEST_F(DenbarProfileStore, ExternalEditsAndCorruptJournalFailClosedWithoutOverwritingEvidence) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    seed(path, "external edit");
    EXPECT_FALSE(store.stage(candidate_profile(), "old", "new"));
    EXPECT_EQ(read_bytes(path), "external edit");
  }
  seed(path, original);
  seed(path.string() + ".journal", "broken journal");
  denbar::profile_store store(path, gate);
  EXPECT_TRUE(store.recover().blocked);
  EXPECT_FALSE(store.confirm_startup());
  EXPECT_FALSE(gate.reserve("client"));
  EXPECT_EQ(read_bytes(path), original);
  EXPECT_EQ(read_bytes(path.string() + ".journal"), "broken journal");
}

TEST_F(DenbarProfileStore, FirstCandidateFailureReturnsToAbsentProfile) {
  std::filesystem::remove(path);
  {
    denbar::profile_store store(path, gate);
    EXPECT_EQ(store.recover().active, nullptr);
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "", "first"));
  }
  {
    denbar::profile_store failed(path, gate);
    EXPECT_TRUE(failed.recover().restart_pending);
  }
  denbar::profile_store recovered(path, gate);
  EXPECT_EQ(recovered.recover().active, nullptr);
  EXPECT_FALSE(std::filesystem::exists(path));
  EXPECT_TRUE(recovered.confirm_startup());
}

TEST_F(DenbarProfileStore, NativeWriterPreservesDestinationWhenTemporaryOrRenameFails) {
  std::filesystem::create_directory(path.string() + ".tmp");
  EXPECT_FALSE(denbar::write_profile_file(path, "replacement"));
  EXPECT_EQ(read_bytes(path), original);
  std::filesystem::remove(path.string() + ".tmp");
  const auto directory_target = directory / "directory-target";
  std::filesystem::create_directory(directory_target);
  seed(directory_target / "retained", "keep");
  EXPECT_FALSE(denbar::write_profile_file(directory_target, "replacement"));
  EXPECT_EQ(read_bytes(directory_target / "retained"), "keep");
  EXPECT_TRUE(denbar::write_profile_file(path, "new bytes"));
  EXPECT_EQ(read_bytes(path), "new bytes");
  EXPECT_TRUE(denbar::write_profile_file(path, std::nullopt));
  EXPECT_FALSE(std::filesystem::exists(path));
}

TEST_F(DenbarProfileStore, SecondProcessCannotRecoverTheLiveProcessesJournal) {
  denbar::profile_store first(path, gate);
  first.recover();
  ASSERT_TRUE(first.confirm_startup());
  ASSERT_TRUE(first.stage(candidate_profile(), "old", "new"));
  const auto candidate_bytes = read_bytes(path);
  const auto journal_bytes = read_bytes(path.string() + ".journal");
  denbar::admission_gate other_gate;
  denbar::profile_store second(path, other_gate);
  EXPECT_TRUE(second.recover().blocked);
  EXPECT_FALSE(second.confirm_startup());
  EXPECT_FALSE(other_gate.reserve("client"));
  EXPECT_EQ(read_bytes(path), candidate_bytes);
  EXPECT_EQ(read_bytes(path.string() + ".journal"), journal_bytes);
}

TEST_F(DenbarProfileStore, ExternalJournalEditsBlockConfigurationAndTransportsWithoutOverwriting) {
  denbar::profile_store store(path, gate);
  store.recover();
  ASSERT_TRUE(store.confirm_startup());
  seed(path.string() + ".journal", "outside edit");
  EXPECT_FALSE(store.stage(candidate_profile(), "old", "new"));
  EXPECT_TRUE(store.status().blocked);
  EXPECT_FALSE(gate.reserve("client"));
  EXPECT_EQ(read_bytes(path), original);
  EXPECT_EQ(read_bytes(path.string() + ".journal"), "outside edit");
}

TEST_F(DenbarProfileStore, StartupCannotConfirmOrRollBackExternalEdits) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
  }
  denbar::profile_store restarted(path, gate);
  ASSERT_TRUE(restarted.recover().restart_pending);
  seed(path, "outside edit");
  EXPECT_FALSE(restarted.confirm_startup());
  EXPECT_FALSE(restarted.rollback("encoder failure"));
  EXPECT_EQ(read_bytes(path), "outside edit");
  EXPECT_FALSE(gate.reserve("client"));
}

TEST_F(DenbarProfileStore, RecoveryRejectsUnknownProfileBytesAndRepeatedRecoveryDoesNotAdvanceState) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
  }
  const auto candidate_bytes = read_bytes(path);
  {
    denbar::profile_store restarted(path, gate);
    ASSERT_TRUE(restarted.recover().restart_pending);
    ASSERT_TRUE(restarted.recover().restart_pending);
    EXPECT_EQ(read_bytes(path), candidate_bytes);
    ASSERT_TRUE(restarted.confirm_startup());
    ASSERT_TRUE(restarted.stage(candidate_profile(), "new", "third"));
  }
  seed(path, "outside edit");
  denbar::profile_store damaged(path, gate);
  EXPECT_TRUE(damaged.recover().blocked);
  EXPECT_EQ(read_bytes(path), "outside edit");
  EXPECT_FALSE(gate.reserve("client"));
}

TEST_F(DenbarProfileStore, InterruptedRollbackCompletesWithoutLosingOldConfigurationOrError) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
  }
  {
    denbar::profile_store restarted(path, gate, [](const auto &target, const auto &bytes) -> std::expected<void, std::string> {
      if (target.extension() == ".status") {
        return std::unexpected("status write failed");
      }
      return denbar::write_profile_file(target, bytes);
    });
    ASSERT_TRUE(restarted.recover().restart_pending);
    EXPECT_FALSE(restarted.rollback("encoder unavailable"));
    EXPECT_EQ(read_bytes(path), original);
    EXPECT_FALSE(gate.reserve("client"));
    EXPECT_FALSE(restarted.rollback("encoder unavailable"));
  }
  denbar::profile_store recovered(path, gate);
  EXPECT_EQ(recovered.recover().error, "encoder unavailable");
  EXPECT_EQ(read_bytes(path), original);
  EXPECT_TRUE(recovered.confirm_startup());
}

TEST_F(DenbarProfileStore, CommittedJournalCleanupFailureNeverRollsBackSuccessfulCandidate) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
  }
  {
    denbar::profile_store restarted(path, gate, [](const auto &target, const auto &bytes) -> std::expected<void, std::string> {
      if (target.extension() == ".journal" && !bytes) {
        return std::unexpected("journal delete failed");
      }
      return denbar::write_profile_file(target, bytes);
    });
    ASSERT_TRUE(restarted.recover().restart_pending);
    ASSERT_TRUE(restarted.confirm_startup());
  }
  const auto candidate_bytes = read_bytes(path);
  denbar::profile_store restarted(path, gate);
  const auto state = restarted.recover();
  ASSERT_NE(state.active, nullptr);
  EXPECT_EQ(state.active->revision, "new");
  EXPECT_FALSE(state.restart_pending);
  EXPECT_EQ(read_bytes(path), candidate_bytes);
  EXPECT_TRUE(restarted.confirm_startup());
}

TEST_F(DenbarProfileStore, PreparedBeforeReplaceCrashKeepsPreviousConfiguration) {
  const auto candidate = nlohmann::json {{"schemaVersion", 1}, {"activeProfileId", "lab"}, {"profiles", {nlohmann::json::parse(candidate_profile())}}}.dump();
  seed(path.string() + ".journal", nlohmann::json {{"schemaVersion", 1}, {"phase", "prepared"}, {"previous", original}, {"candidate", candidate}, {"error", ""}}.dump());
  denbar::profile_store store(path, gate);
  EXPECT_FALSE(store.recover().restart_pending);
  EXPECT_EQ(read_bytes(path), original);
  EXPECT_TRUE(store.confirm_startup());
}

TEST_F(DenbarProfileStore, ApplyingOneProfilePreservesOtherProfilesAndUsesServerRevision) {
  auto collection = nlohmann::json::parse(original);
  auto other = nlohmann::json::parse(candidate_profile());
  other["id"] = "other";
  collection["profiles"].push_back(other);
  seed(path, collection.dump());
  denbar::profile_store store(path, gate);
  store.recover();
  ASSERT_TRUE(store.confirm_startup());
  ASSERT_TRUE(store.stage(candidate_profile(), "old", "server-generated"));
  const auto saved = nlohmann::json::parse(read_bytes(path));
  EXPECT_EQ(saved["profiles"][0]["revision"], "server-generated");
  EXPECT_EQ(saved["profiles"][1], other);
}

TEST_F(DenbarProfileStore, FailedCommittedPolicyCanBeRepairedWithoutOpeningTransportAdmission) {
  denbar::profile_store store(path, gate);
  ASSERT_NE(store.recover().active, nullptr);
  store.block_startup("hardware unavailable");
  EXPECT_TRUE(store.status().blocked);
  EXPECT_TRUE(store.status().can_apply);
  EXPECT_FALSE(store.confirm_startup());
  EXPECT_FALSE(gate.reserve("client"));
  EXPECT_FALSE(store.stage("{}", "old", "new"));
  EXPECT_FALSE(gate.reserve("client"));
  ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
  EXPECT_TRUE(store.status().restart_pending);
  EXPECT_FALSE(gate.reserve("client"));
}

TEST_F(DenbarProfileStore, CommittedMarkerSurvivesUntilOldFailureStatusIsRemoved) {
  {
    denbar::profile_store store(path, gate);
    store.recover();
    ASSERT_TRUE(store.confirm_startup());
    ASSERT_TRUE(store.stage(candidate_profile(), "old", "new"));
  }
  seed(path.string() + ".status", R"({"error":"historical failure"})");
  {
    denbar::profile_store restarted(path, gate, [](const auto &target, const auto &bytes) -> std::expected<void, std::string> {
      if (target.extension() == ".status" && !bytes) {
        return std::unexpected("status cleanup interrupted");
      }
      return denbar::write_profile_file(target, bytes);
    });
    ASSERT_TRUE(restarted.recover().restart_pending);
    ASSERT_TRUE(restarted.confirm_startup());
    ASSERT_TRUE(std::filesystem::exists(path.string() + ".journal"));
    EXPECT_EQ(nlohmann::json::parse(read_bytes(path.string() + ".journal"))["phase"], "committed");
  }
  denbar::profile_store recovered(path, gate);
  const auto state = recovered.recover();
  ASSERT_NE(state.active, nullptr);
  EXPECT_EQ(state.active->revision, "new");
  EXPECT_TRUE(state.error.empty());
  EXPECT_FALSE(std::filesystem::exists(path.string() + ".status"));
  EXPECT_TRUE(recovered.confirm_startup());
}

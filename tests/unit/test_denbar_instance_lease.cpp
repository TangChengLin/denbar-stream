/**
 * @file tests/unit/test_denbar_instance_lease.cpp
 * @brief Offline Java and box doubles exercise real instance admission and lease recovery.
 */
// test includes
#include "../tests_common.h"

#ifdef _WIN32
  // test includes
  #include "../denbar/instance_lease_fixture.h"

  // standard includes
  #include <algorithm>
  #include <vector>

  // local includes
  #include "src/denbar/instance/lease.h"
  #include "src/uuid.h"

namespace {
  using namespace denbar::instance;
  using testing_support::DenbarInstanceLease;

  /** @brief Page opens and forbidden assignments do nothing. A valid command permits only one POST. */
  TEST_F(DenbarInstanceLease, ReceiptWindowReportAndResultAreOrderedAndDurable) {
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(posts, 0);
    context.expires = now + 2999;
    ASSERT_EQ(deliver(command).at("success"), true);
    EXPECT_EQ(ttl, 2);
    EXPECT_EQ(trace, (std::vector<std::string> {"ack", "context", "open", "window_open", "result"}));
    command["id"] = new_id();
    EXPECT_EQ(deliver(command).at("success"), true);
    restart();
    ASSERT_TRUE(lease->reconcile());
    EXPECT_EQ(deliver(command).at("success"), true);
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(journal->checkpoint().at("deadline"), now + 2000);
    EXPECT_TRUE(events.empty());
    pair();
    ASSERT_TRUE(lease->poll());
    EXPECT_EQ(trace.back(), "authorized");
    ASSERT_TRUE(lease->poll());
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "authorized"), 1);
    ASSERT_EQ(deliver(recycle).at("success"), true);
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(clients.empty());
    EXPECT_FALSE(lease->poll());
    EXPECT_FALSE(lease->recheck(context.session, context.lease, host.boot, "different"));
    EXPECT_EQ(deliver(envelope("cmd.restore", {{"commandId", new_id()}})).at("success"), false);
  }

  /** @brief Ten offline sessions require ten explicit rechecks and leave no previous trust. */
  TEST_F(DenbarInstanceLease, TenIndependentDesktopLeasesAndOrderedMediaEvidence) {
    for (int i = 0; i < 10; ++i) {
      next();
      ASSERT_EQ(deliver(command).at("success"), true);
      EXPECT_EQ(ttl, 120);
      pair();
      ASSERT_TRUE(lease->poll());
      media_state.update({{"idle", false}, {"streams", 1}, {"appId", context.app}, {"appOwner", context.session}, {"runId", new_id()}, {"certificateSha256", context.client}, {"connected", true}, {"frameSent", false}});
      ASSERT_TRUE(lease->poll());
      media_state["frameSent"] = true;
      ASSERT_TRUE(lease->poll());
      ASSERT_TRUE(lease->poll());
      media_state.update({{"idle", true}, {"streams", 0}, {"connected", false}});
      ASSERT_TRUE(lease->poll());
      ASSERT_EQ(events.size(), 3u);
      EXPECT_EQ(events[0].at("payload").at("kind"), "CLIENT_CONNECTED");
      EXPECT_EQ(events[1].at("payload").at("kind"), "FIRST_FRAME");
      EXPECT_EQ(events[1].at("payload").at("reason"), "complete_video_send");
      EXPECT_EQ(events[2].at("payload").at("kind"), "CLIENT_DISCONNECTED");
      EXPECT_EQ(events[2].at("payload").at("sessionId"), context.session);
      events.clear();
      ASSERT_EQ(deliver(recycle).at("success"), true);
      ASSERT_EQ(deliver(recycle).at("success"), true);
      EXPECT_EQ(posts, i + 1);
      EXPECT_EQ(unpairs, i + 1);
      EXPECT_EQ(deletes, i + 1);
      EXPECT_EQ(closes, i + 1);
      EXPECT_TRUE(proofs.back().complete());
      EXPECT_TRUE(clients.empty());
      EXPECT_TRUE(recheck());
      EXPECT_FALSE(recheck());
    }
  }

  /** @brief Missing or stale authority cannot open a window even with a syntactically valid command. */
  TEST_F(DenbarInstanceLease, ContextSourceAndRoleAreNeverGuessed) {
    lab.negotiated = false;
    EXPECT_EQ(deliver(command).at("reason"), "capability_unavailable");
    lab.negotiated = true;
    const auto reject = [&] {
      EXPECT_EQ(deliver(command).at("success"), false);
      EXPECT_EQ(posts, 0);
      next();
    };
    next();
    context.asset = "elsewhere";
    reject();
    context.command = new_id();
    reject();
    context.session = new_id();
    reject();
    context.host = "different";
    reject();
    context.tester = "other";
    reject();
    context.boot = new_id();
    reject();
    context.lease.clear();
    reject();
    context.source = host.address;
    reject();
    context.source = "192.0.2.5";
    reject();
    context.role = "";
    reject();
    context.client = "invalid";
    reject();
    context.app = "1811640719";
    reject();
    context.version = "other-version";
    reject();
    context.expires = now + 999;
    reject();
    context.limit = 0;
    reject();
    command["ts"] = now - 90000;
    reject();
    command["payload"]["downloadUrl"] = "https://invalid.example/" + new_id();
    reject();
    fault = "csrf";
    reject();
    fault.clear();
    context.limit = 3;
    ASSERT_EQ(deliver(command).at("success"), true);
    EXPECT_EQ(ttl, 3);
  }

  /** @brief Only two explicitly registered numeric media ports can pass the eligibility check. */
  TEST_F(DenbarInstanceLease, ObservedPortsMustMatchExplicitEnrollment) {
    const json ports {{"httpPort", 48989}, {"httpsPort", 48984}};
    const auto invalid = [&](const json &value) {
      host.enroll_ports(value);
      EXPECT_EQ(host.http_port, 0u);
      EXPECT_EQ(host.https_port, 0u);
      EXPECT_FALSE(lease->announce());
    };
    invalid(nullptr);
    invalid(json::object());
    invalid({{"httpPort", 47989}});
    for (const auto &bad : json::array({nullptr, false, 0, -1, 65536, 47989.0, "47989", 47984, UINT64_MAX})) {
      invalid({{"httpPort", bad}, {"httpsPort", 47984}});
    }
    invalid({{"httpPort", 47989}, {"httpsPort", 0}});
    host.enroll_ports(ports);
    EXPECT_FALSE(lease->announce());
    media_state.update(ports);
    EXPECT_TRUE(lease->announce());
    media_state["httpsPort"] = 48984.0;
    EXPECT_FALSE(lease->announce());
    media_state.update(ports);
    ASSERT_EQ(deliver(command).at("success"), true);
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(journal->checkpoint().at("httpPort"), 48989);
    EXPECT_EQ(journal->checkpoint().at("httpsPort"), 48984);
  }

  /** @brief Running wrappers do not compensate for missing desktop, input, real telemetry or persistent trust. */
  TEST_F(DenbarInstanceLease, UnknownHostStateFailsClosed) {
    for (auto field : {&host_t::captured, &host_t::media_running, &host_t::input_ready, &host_t::telemetry, &host_t::clean}) {
      host.*field = false;
      EXPECT_EQ(deliver(command).at("reason"), "host_not_ready");
      host.*field = true;
      next();
      restart();
    }
    for (const auto field : {"persistent", "desktop", "idle", "inputsIdle", "inputReady", "inputInitialized", "encrypted", "pairingIdle"}) {
      media_state[field] = false;
      EXPECT_EQ(deliver(command).at("reason"), "host_not_ready");
      media_state[field] = true;
      next();
      restart();
    }
    clients.push_back({{"uuid", uuid}, {"enabled", false}, {"directDesktopOrigin", "imported"}});
    EXPECT_EQ(deliver(command).at("reason"), "host_not_ready");
    EXPECT_EQ(posts, 0);
    EXPECT_EQ(unpairs, 0);
    EXPECT_EQ(clients.size(), 1u);
  }

  /** @brief A lost response is never interpreted as 201, and replay cannot extend the deadline. */
  TEST_F(DenbarInstanceLease, LostPostIsQueriedNotRepeated) {
    fault = "lost";
    EXPECT_EQ(deliver(command).at("reason"), "window_unconfirmed");
    EXPECT_GT(reads, 0);
    EXPECT_EQ(deletes, 1);
    EXPECT_TRUE(window.is_null());
    restart();
    EXPECT_FALSE(lease->reconcile());
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 1);
  }

  /** @brief A 409 leaves the machine isolated and never implies successful window creation. */
  TEST_F(DenbarInstanceLease, ConflictReadsTheOriginalLeaseAndRemainsIsolated) {
    fault = "409";
    EXPECT_EQ(deliver(command).at("reason"), "window_unconfirmed");
    EXPECT_GT(reads, 0);
    next();
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(events.empty());
  }

  /** @brief A late authority confirmation after 90 seconds cannot permit a native handshake. */
  TEST_F(DenbarInstanceLease, LateAcknowledgementClosesBeforeReturningFailure) {
    fault = "late";
    EXPECT_EQ(deliver(command).at("reason"), "window_report_unconfirmed");
    EXPECT_TRUE(window.is_null());
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 1);
  }

  /** @brief A stale box cannot obtain an authorized report for a wrong role, certificate or UUID. */
  TEST_F(DenbarInstanceLease, WrongCertificateNeverProducesAuthorizationOrMediaEvents) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    clients.front()["certificateSha256"] = std::string(64, 'C');
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(events.empty());
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "authorized"), 0);
    EXPECT_EQ(unpairs, 1);
  }

  /** @brief Mixed trust is never repaired using a global deletion or an inferred UUID. */
  TEST_F(DenbarInstanceLease, DirectAndDuplicateClientsPreservedOnReconciliationFailure) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    auto duplicate = clients.front();
    duplicate["directDesktopOrigin"] = "paired";
    clients.push_back(duplicate);
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(unpairs, 0);
    EXPECT_EQ(clients.size(), 2u);
    EXPECT_FALSE(recheck());
  }

  /** @brief A box finishing between the GET and DELETE must still be withdrawn. */
  TEST_F(DenbarInstanceLease, ClosingRaceFindsTheOriginalUuidAfterWindowDisappears) {
    ASSERT_EQ(deliver(command).at("success"), true);
    fault = "race";
    ASSERT_EQ(deliver(recycle).at("success"), true);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(closes, 0);
    EXPECT_TRUE(recheck());
  }

  /** @brief Failure to write revocation must survive a restart and retry exactly the disabled client. */
  TEST_F(DenbarInstanceLease, Revocation503AndFalseStatusCannotRestoreEligibility) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    fault = "503";
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_FALSE(proofs.back().complete());
    EXPECT_EQ(clients.front().at("enabled"), false);
    EXPECT_EQ(journal->checkpoint().at("uuid"), uuid);
    EXPECT_FALSE(recheck());
    restart();
    fault = "status_false";
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_FALSE(recheck());
    fault.clear();
    refused = false;
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_TRUE(clients.empty());
    EXPECT_FALSE(recheck());
    refused = true;
    EXPECT_TRUE(lease->retry_cleanup());
    EXPECT_EQ(unpairs, 3);
    EXPECT_EQ(deletes, 1);
    EXPECT_TRUE(recheck());
  }

  /** @brief A dropped unpair response requires persistent verification and independent refusal. */
  TEST_F(DenbarInstanceLease, LostRevocationDoesNotAuthorizeOnWindow404Alone) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    window = nullptr;
    fault = "unpair_drop";
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(unpairs, 1);
    media_state["persistent"] = false;
    EXPECT_FALSE(lease->retry_cleanup());
    media_state["persistent"] = true;
    refused = false;
    EXPECT_FALSE(lease->retry_cleanup());
    refused = true;
    ASSERT_TRUE(lease->retry_cleanup());
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(recheck());
  }

  /** @brief An unrelated recycle and unknown save must not close even a running desktop. */
  TEST_F(DenbarInstanceLease, UnknownOwnershipSaveOrResidualStopsGlobalClose) {
    ASSERT_EQ(deliver(command).at("success"), true);
    auto other = envelope("cmd.recycle", {{"commandId", new_id()}, {"sessionId", new_id()}});
    EXPECT_EQ(deliver(other).at("reason"), "wrong_session");
    EXPECT_EQ(deletes, 0);
    pair();
    ASSERT_TRUE(lease->poll());
    save = std::nullopt;
    media_state.update({{"appId", context.app}, {"appOwner", context.session}});
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(closes, 0);
    EXPECT_EQ(unpairs, 1);
    save = true;
    EXPECT_FALSE(lease->retry_cleanup());
    save = false;
    host.clean = false;
    EXPECT_FALSE(lease->retry_cleanup());
    host.clean = true;
    media_state["appOwner"] = new_id();
    EXPECT_FALSE(lease->retry_cleanup());
    media_state["appOwner"] = context.session;
    media_state["inputsIdle"] = false;
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_EQ(closes, 0);
    media_state["inputsIdle"] = true;
    fault = "close_drop";
    EXPECT_FALSE(lease->retry_cleanup());
    fault = "cleanup_ack";
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_FALSE(recheck());
    fault.clear();
    ASSERT_TRUE(lease->retry_cleanup());
    EXPECT_EQ(closes, 1);
    host.boot = new_id();
    EXPECT_FALSE(recheck());
  }

  /** @brief No events or recovery are accepted from a replaced media process or connection. */
  TEST_F(DenbarInstanceLease, ReplacementGenerationCannotResumeTheLease) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    lab.negotiated = false;
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(clients.size(), 1u);
    restart();
    EXPECT_FALSE(lease->reconcile());
    lab.negotiated = true;
    media_state["generation"] = new_id();
    EXPECT_FALSE(lease->reconcile());
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(events.empty());
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_FALSE(recheck());
  }

  /** @brief Simulate an installed game, with separate lifetimes for launcher and actual process. */
  class DenbarInstanceGame: public DenbarInstanceLease {
  protected:
    game_state_t process;  ///< No real user programs are launched by this fixture.
    int arms {};  ///< Number of consumed permits.
    int stops {};  ///< Graceful close attempts against the current generation.
    game_port_t broker {
      [&](const permit_t &permit) {
        EXPECT_EQ(journal->checkpoint().at("phase"), "arming");
        EXPECT_EQ(permit.session, context.session);
        EXPECT_TRUE(ulid(permit.generation));
        EXPECT_EQ(permit.version, host.game);
        EXPECT_EQ(permit.expires, context.expires);
        ++arms;
        process = {game_phase_e::waiting, permit.generation};
        return fault != "arm";
      },
      [&] {
        return process;
      },
      [&](std::string_view generation, bool stop) {
        if (generation != process.generation) {
          return false;
        }
        if (process.phase == game_phase_e::running && stop && !stops) {
          ++stops;
        }
        return process.phase == game_phase_e::waiting || process.phase == game_phase_e::exited;
      },
    };  ///< Local process observer with no command strings.

    /** @brief Configure the unique role and preinstalled catalog entry. */
    void title() {
      host.game = "1.0.3";
      context.game = "LAB_GAME_01";
      context.role = "game";
      context.app = "1811640719";
      context.version = host.game;
      media_state["game"] = true;
      command["payload"]["gameId"] = context.game;
    }

    /** @brief Simulate the authorized ordinary-user launcher and a real new process identity. */
    void launch() {
      title();
      ASSERT_EQ(deliver(command).at("success"), true);
      EXPECT_EQ(arms, posts - 1);
      pair();
      ASSERT_TRUE(lease->poll());
      EXPECT_EQ(arms, posts);
      process = {game_phase_e::running, process.generation, 712, 4321, 0, true};
      media_state.update({{"appId", context.app}, {"appOwner", context.session}});
      ASSERT_TRUE(lease->poll());
      ASSERT_EQ(journal->checkpoint().at("gamePid"), 712);
    }
  };

  /** @brief Even a present broker and correct installation cannot enable a title on D1. */
  TEST_F(DenbarInstanceGame, ManualDesktopAuditNeverEnablesGames) {
    title();
    lease->attach_game(broker);
    lab.manual_review = std::move(lab.cleanup);
    EXPECT_EQ(deliver(command).at("reason"), "context_mismatch");
    EXPECT_EQ(posts, 0);
    EXPECT_EQ(arms, 0);
  }

  /** @brief Only local subpaths with a regular executable suffix are eligible for hashing. */
  TEST_F(DenbarInstanceGame, NoArgumentsScriptsOrUntrustedPaths) {
    EXPECT_TRUE(game_path("Approved Title/game.exe"));
    for (const auto path : {"", "game.exe", "C:/Games/game.exe", "A\\B.exe", "/a/game.exe", "//server/share/app.exe", "A/../Game.exe", "A/./game.exe", "A//game.exe", "A./game.exe", "A /game.exe", "A/game.cmd", "A/game.exe -debug", "A/game:ads.exe", "A/game.exe\" /run \"other.exe", "A/game\ngame.exe", "A/.exe"}) {
      EXPECT_FALSE(game_path(path));
    }
    EXPECT_FALSE(game_path(std::string("A/\0evil.exe", 11)));
    EXPECT_FALSE(game_path(std::string(513, 'x') + "/game.exe"));
    game_port_t missing;
    EXPECT_THROW(lease->attach_game(missing), std::invalid_argument);
    lease->attach_game(broker);
    EXPECT_THROW(lease->attach_game(broker), std::invalid_argument);
  }

  /** @brief A missing or changed single-title installation must never fall back to desktop. */
  TEST_F(DenbarInstanceGame, RequiresBrokerExpectedVersionAndExclusiveEntry) {
    title();
    EXPECT_EQ(deliver(command).at("reason"), "game_launcher_unavailable");
    lease->attach_game(broker);
    next();
    title();
    context.version = "newer";
    EXPECT_EQ(deliver(command).at("success"), false);
    next();
    title();
    context.role = "desktop";
    EXPECT_EQ(deliver(command).at("success"), false);
    next();
    title();
    context.app = "7608024";
    EXPECT_EQ(deliver(command).at("success"), false);
    next();
    title();
    media_state["game"] = false;
    EXPECT_EQ(deliver(command).at("reason"), "game_launcher_unavailable");
    EXPECT_EQ(posts, 0);
    next();
    title();
    fault = "missing_launcher";
    EXPECT_EQ(deliver(command).at("reason"), "game_launcher_unavailable");
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(arms, 0);
  }

  /** @brief Losing the launcher never produces a false exit. Actual exit is reported once per generation. */
  TEST_F(DenbarInstanceGame, SeparateLauncherCrashRealExitAndRelaunch) {
    lease->attach_game(broker);
    std::string prior;
    for (const auto exit_code : {42u, 0u}) {
      next();
      ASSERT_NO_FATAL_FAILURE(launch());
      ASSERT_NE(process.generation, prior);
      prior = process.generation;
      process.launcher_alive = false;
      EXPECT_TRUE(lease->poll());
      EXPECT_TRUE(events.empty());
      EXPECT_EQ(journal->checkpoint().at("launcherAlive"), false);
      process.phase = game_phase_e::exited;
      process.exit_code = exit_code;
      EXPECT_FALSE(lease->poll());
      EXPECT_FALSE(lease->poll());
      ASSERT_EQ(events.size(), 1u);
      EXPECT_EQ(events[0].at("payload").at("kind"), "GAME_EXITED");
      EXPECT_EQ(events[0].at("payload").at("sessionId"), context.session);
      EXPECT_EQ(journal->checkpoint().at("exitCode"), exit_code);
      events.clear();
      EXPECT_EQ(deliver(recycle).at("success"), true);
      EXPECT_EQ(deliver(recycle).at("success"), true);
      EXPECT_EQ(arms, posts);
      EXPECT_EQ(unpairs, posts);
      EXPECT_EQ(closes, posts);
      EXPECT_EQ(deletes, posts);
      EXPECT_TRUE(recheck());
    }
    EXPECT_EQ(arms, 2);
    EXPECT_EQ(stops, 0);
  }

  /** @brief A stop wins the exit race without closing an unrelated entry or losing an unknown save. */
  TEST_F(DenbarInstanceGame, GracefulCloseRequiresNoSaveAndExitEvidence) {
    lease->attach_game(broker);
    ASSERT_NO_FATAL_FAILURE(launch());
    save.reset();
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(stops, 0);
    EXPECT_EQ(unpairs, 1);
    save = false;
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_EQ(stops, 1);
    EXPECT_EQ(closes, 0);
    process.phase = game_phase_e::exited;
    EXPECT_TRUE(lease->retry_cleanup());
    EXPECT_TRUE(lease->retry_cleanup());
    EXPECT_EQ(stops, 1);
    EXPECT_EQ(closes, 1);
    EXPECT_EQ(unpairs, 1);
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(events.empty());
    EXPECT_TRUE(recheck());
  }

  /** @brief A matching PID from another creation time cannot inherit the lease. */
  TEST_F(DenbarInstanceGame, PidReuseOrMissingHandleCannotRestoreTrust) {
    lease->attach_game(broker);
    ASSERT_NO_FATAL_FAILURE(launch());
    ++process.created;
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(unpairs, 1);
    restart();
    EXPECT_FALSE(lease->reconcile());
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(closes, 0);
    EXPECT_FALSE(recheck());
    EXPECT_EQ(arms, 1);
  }

  /** @brief An unarmed or wrong-generation broker never receives a second attempt for this session. */
  TEST_F(DenbarInstanceGame, FailedLaunchRevokesTheClientAndNeverStartsDesktop) {
    lease->attach_game(broker);
    title();
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    fault = "arm";
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(arms, 1);
    EXPECT_EQ(unpairs, 1);
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(events.empty());
  }

  /** @brief No acknowledgement or management effect is permitted before durable receipt. */
  TEST_F(DenbarInstanceLease, NoReceiptWhenTheCommandJournalCannotWrite) {
    ASSERT_NO_FATAL_FAILURE(deny_writes("CREATE TRIGGER fail BEFORE INSERT ON commands BEGIN SELECT RAISE(ABORT,'unavailable'); END"));
    EXPECT_THROW(deliver(command), std::runtime_error);
    EXPECT_TRUE(trace.empty());
    EXPECT_EQ(posts, 0);
    EXPECT_TRUE(journal->last_completed().empty());
  }

  /** @brief Failure to commit the first ownership marker precludes an HTTP POST. */
  TEST_F(DenbarInstanceLease, CheckpointFailureBeforeOpenPreventsAnyMutation) {
    ASSERT_NO_FATAL_FAILURE(deny_writes("CREATE TRIGGER fail BEFORE UPDATE OF state ON host BEGIN SELECT RAISE(ABORT,'unavailable'); END"));
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 0);
    EXPECT_EQ(deletes, 0);
    EXPECT_TRUE(journal->checkpoint().is_null());
  }

  /** @brief Preserve the durable opening marker and freeze only the known lease after an I/O failure. */
  TEST_F(DenbarInstanceLease, CheckpointLossAfter201ClosesTheOriginalWindowWithoutReopening) {
    ASSERT_NO_FATAL_FAILURE(deny_writes(R"SQL(CREATE TRIGGER fail BEFORE UPDATE OF state ON host
      WHEN instr(NEW.state,'"phase":"opening"')=0 BEGIN SELECT RAISE(ABORT,'unavailable'); END)SQL"));
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(journal->checkpoint().at("phase"), "opening");
    EXPECT_TRUE(window.is_null());
    EXPECT_EQ(deletes, 1);
    restart();
    EXPECT_FALSE(lease->reconcile());
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_FALSE(recheck());
  }

  /** @brief Publish local evidence before admission, including repeated connects with no work to do. */
  TEST_F(DenbarInstanceLease, RegistrationAndChangesNeverOpenAWindow) {
    int updates {};
    lab.evidence = [&](const host_t &observed, const json &state) {
      ++updates;
      EXPECT_EQ(observed.boot, host.boot);
      EXPECT_EQ(state.at("mediaSha256"), host.certificate);
      return fault != "evidence";
    };
    lab.negotiated = false;
    EXPECT_FALSE(lease->announce());
    EXPECT_EQ(updates, 0);
    lab.negotiated = true;
    EXPECT_TRUE(lease->announce());
    host.captured = false;
    EXPECT_FALSE(lease->announce());
    host.captured = true;
    EXPECT_TRUE(lease->announce());
    fault = "evidence";
    EXPECT_FALSE(lease->announce());
    EXPECT_EQ(updates, 4);
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 0);
  }

  /** @brief A disconnected invitation is closed once. Redelivery cannot create, extend or revive it. */
  TEST_F(DenbarInstanceLease, SignalingLossFreezesUnpairedSession) {
    ASSERT_EQ(deliver(command).at("success"), true);
    lease->disconnected();
    EXPECT_FALSE(lab.negotiated);
    EXPECT_TRUE(window.is_null());
    EXPECT_FALSE(lease->poll());
    lease->disconnected();
    EXPECT_EQ(deletes, 1);
    lab.negotiated = true;
    EXPECT_FALSE(lease->announce());
    EXPECT_EQ(deliver(command).at("success"), true);  // Immutable historical result only.
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(window.is_null());
    EXPECT_EQ(deliver(recycle).at("success"), true);
    EXPECT_TRUE(recheck());
  }

  /** @brief An existing client survives a temporary reporting outage but cannot outlive its lease. */
  TEST_F(DenbarInstanceLease, ReconnectRequiresFreshContextAndOfflineExpiryRevokesOnce) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    lease->disconnected();
    now += 16000;
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(clients.size(), 1u);
    lab.negotiated = true;
    const auto original = context.lease;
    context.lease = new_id();
    EXPECT_FALSE(lease->announce());
    EXPECT_FALSE(lease->poll());
    context.lease = original;
    EXPECT_FALSE(lease->announce());
    EXPECT_TRUE(lease->poll());
    lease->disconnected();
    now = context.expires;
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(clients.empty());
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(posts, 1);
    EXPECT_FALSE(recheck());
  }

  /** @brief Reject a changed host certificate or port even if process and GPU checks remain green. */
  TEST_F(DenbarInstanceLease, EnrolledMediaFingerprintAndPortsMustMatch) {
    for (const auto field : {"mediaSha256", "httpsPort", "httpPort", "hostId"}) {
      const auto initial = media_state.at(field);
      media_state[field] = "changed";
      EXPECT_EQ(deliver(command).at("reason"), "host_not_ready");
      media_state[field] = initial;
      next();
      restart();
    }
    EXPECT_EQ(posts, 0);
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    media_state["mediaSha256"] = std::string(64, '9');
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(unpairs, 0);
    EXPECT_EQ(deletes, 0);
    EXPECT_FALSE(recheck());
  }

  /** @brief An explicit rejection remains a rejection even if the record disappears out of band. */
  TEST_F(DenbarInstanceLease, DisappearingClientAfterFalseStatusDoesNotProveRevocation) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    fault = "status_false";
    EXPECT_EQ(deliver(recycle).at("success"), false);
    clients.clear();
    fault.clear();
    restart();
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_FALSE(lease->available());
    EXPECT_FALSE(recheck());
    EXPECT_EQ(unpairs, 1);
  }

  /** @brief Closing a known lease gives no authority to reuse a changed or unobservable host. */
  TEST_F(DenbarInstanceLease, CleanupDoesNotImplicitlyRecheckOrTransferTheAsset) {
    ASSERT_EQ(deliver(command).at("success"), true);
    host.captured = false;
    EXPECT_EQ(deliver(recycle).at("success"), true);
    EXPECT_FALSE(lease->available());
    EXPECT_FALSE(recheck());
    host.captured = true;
    const auto original = host;
    host.asset = "replacement";
    EXPECT_FALSE(recheck());
    host = original;
    host.tester = "another-tester";
    EXPECT_FALSE(recheck());
    host = original;
    host.input_ready = false;
    EXPECT_FALSE(recheck());
    host = original;
    host.clean = false;
    EXPECT_FALSE(recheck());
    host = original;
    EXPECT_TRUE(recheck());
    EXPECT_TRUE(lease->available());
    EXPECT_FALSE(recheck());
  }

  /** @brief A role change, disabled record or fabricated UUID never yields a second authorization. */
  TEST_F(DenbarInstanceLease, MismatchedPairingCannotAuthorizeOrSelectAnotherClient) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    window["clientUuid"] = uuid_util::uuid_t::generate().string();
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(unpairs, 0);
    EXPECT_TRUE(events.empty());
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "authorized"), 0);
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(clients.size(), 1u);
    EXPECT_EQ(closes, 0);
  }

  /** @brief Lost authorization acknowledgement revokes a known client before any event is sent. */
  TEST_F(DenbarInstanceLease, MissingAuthorizationReceiptRevokesGrantedClient) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    lab.report = [](const binding_t &, std::string_view) -> bool {
      throw std::runtime_error("unavailable");
    };
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(events.empty());
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(clients.empty());
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(deliver(recycle).at("success"), true);
    EXPECT_EQ(unpairs, 1);
  }

  /** @brief Even a successful list read cannot authorize a client after the original deadline. */
  TEST_F(DenbarInstanceLease, DeadlineDuringClientLookupPreventsTheAuthorizationReport) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    fault = "late_list";
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "authorized"), 0);
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(window.is_null());
    EXPECT_TRUE(clients.empty());
    EXPECT_FALSE(lease->available());
  }

  /** @brief A new boot must immediately withdraw a surviving invitation on the original media identity. */
  TEST_F(DenbarInstanceLease, OldBootCannotLeaveAnInvitationForTheNextProcess) {
    ASSERT_EQ(deliver(command).at("success"), true);
    const auto deadline = journal->checkpoint().at("deadline");
    host.boot = new_id();
    restart();
    EXPECT_FALSE(lease->reconcile());
    EXPECT_TRUE(window.is_null());
    EXPECT_EQ(deletes, 1);
    EXPECT_FALSE(lease->available());
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(journal->checkpoint().at("deadline"), deadline);
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(events.empty());
  }

  /** @brief A surviving grant is revoked by its UUID when the instance boot changes. */
  TEST_F(DenbarInstanceLease, OldBootCannotKeepAnAuthorizedDesktopOnTheOriginalMedia) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    host.boot = new_id();
    restart();
    EXPECT_FALSE(lease->reconcile());
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(clients.empty());
    EXPECT_FALSE(lease->available());
    EXPECT_FALSE(recheck());
  }

  /** @brief D1 accepts a local audit in lieu of D2 reporting and never restores dispatch. */
  TEST_F(DenbarInstanceLease, ManualDesktopAuditDoesNotPermitRecheckOrASecondSession) {
    bind_desktop();
    lab.cleanup = {};
    lab.manual_review = [&](const binding_t &owner, const cleanup_t &proof) {
      EXPECT_EQ(owner.uuid, uuid);
      EXPECT_EQ(owner.session, context.session);
      EXPECT_TRUE(proof.complete());
      EXPECT_EQ(journal->checkpoint().at("phase"), "verified");
      proofs.emplace_back(proof);
      return true;
    };
    ASSERT_TRUE(lease->announce());
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    ASSERT_TRUE(lease->apply(update(desktop_action_e::revoke)));
    ASSERT_EQ(deliver(recycle).at("success"), true);
    EXPECT_EQ(deliver(recycle).at("success"), true);
    EXPECT_EQ(proofs.size(), 1u);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(journal->checkpoint().at("phase"), "cleaned");
    EXPECT_FALSE(recheck());
    lab.cleanup = std::move(lab.manual_review);
    restart();
    EXPECT_FALSE(lease->announce());
    EXPECT_FALSE(lease->reconcile());
    EXPECT_EQ(journal->checkpoint().at("phase"), "cleaned");
    EXPECT_FALSE(recheck());
    next();
    EXPECT_EQ(deliver(command).at("reason"), "host_isolated");
    EXPECT_EQ(posts, 1);
  }

  /** @brief The evidence and context calls must not exchange the one-shot audit for the reusable path. */
  TEST_F(DenbarInstanceLease, LifecycleChangedDuringContextLookupCannotOpen) {
    bind_desktop();
    lab.manual_review = std::move(lab.cleanup);
    lab.context = [&](const auto &, const auto &) {
      lab.cleanup = std::move(lab.manual_review);
      return context;
    };
    EXPECT_EQ(deliver(command).at("reason"), "host_changed");
    EXPECT_TRUE(journal->checkpoint().is_null());
    EXPECT_EQ(posts, 0);
    EXPECT_FALSE(lease->available());
  }

  /** @brief Neither a changed lifecycle nor a missing audit can confirm a one-shot lease. */
  TEST_F(DenbarInstanceLease, ManualDesktopAuditCannotBeReplacedWithAutomaticCleanup) {
    bind_desktop();
    auto automatic = std::move(lab.cleanup);
    lab.manual_review = [&](const binding_t &, const cleanup_t &proof) {
      proofs.emplace_back(proof);
      return false;
    };
    ASSERT_EQ(deliver(command).at("success"), true);
    ASSERT_TRUE(lease->apply(update(desktop_action_e::revoke, false)));
    ASSERT_EQ(deliver(recycle).at("reason"), "cleanup_unconfirmed");
    EXPECT_TRUE(window.is_null());
    ASSERT_EQ(proofs.size(), 1u);
    EXPECT_TRUE(proofs.front().complete());
    lab.manual_review = {};
    lab.cleanup = std::move(automatic);
    restart();
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_EQ(proofs.size(), 1u);
    EXPECT_FALSE(recheck());
    EXPECT_FALSE(lease->available());
  }

  /** @brief The two mutually exclusive cleanup paths cannot be negotiated together or switched in flight. */
  TEST_F(DenbarInstanceLease, MixedLifecycleCannotOpenOrConfirmAnInvitation) {
    lab.manual_review = lab.cleanup;
    EXPECT_FALSE(lease->announce());
    EXPECT_EQ(deliver(command).at("reason"), "capability_unavailable");
    EXPECT_EQ(posts, 0);
    lab.cleanup = {};
    next();
    bind_desktop();
    ASSERT_EQ(deliver(command).at("success"), true);
    lab.cleanup = std::move(lab.manual_review);
    pair();
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(window.is_null());
    EXPECT_TRUE(clients.empty());
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "authorized"), 0);
    EXPECT_FALSE(recheck());
  }

  /** @brief Capability negotiation must include the ability to confirm cleanup and certificate rejection. */
  TEST_F(DenbarInstanceLease, MissingCleanupCapabilityCannotOpenEvenOneWindow) {
    lab.cleanup = {};
    EXPECT_FALSE(lease->announce());
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 0);
    EXPECT_TRUE(window.is_null());
  }

  /** @brief A newly imported client invalidates an outstanding invitation without becoming its unpair target. */
  TEST_F(DenbarInstanceLease, WaitingInvitationMustFreezeWhenAnotherTrustAppears) {
    ASSERT_EQ(deliver(command).at("success"), true);
    clients.push_back({{"uuid", uuid}, {"enabled", true}, {"directDesktopOrigin", "imported"}});
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(window.is_null());
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(unpairs, 0);
    EXPECT_EQ(clients.size(), 1u);
    EXPECT_TRUE(events.empty());
  }

  /** @brief A client may finish pairing between two successful reads of the same window. */
  TEST_F(DenbarInstanceLease, HandshakeDuringListInspectionIsReconciledWithoutAnotherPost) {
    ASSERT_EQ(deliver(command).at("success"), true);
    fault = "pair_in_list";
    ASSERT_TRUE(lease->poll());
    EXPECT_EQ(reads, 2);
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(unpairs, 0);
    EXPECT_EQ(trace.back(), "authorized");
    ASSERT_TRUE(lease->poll());
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "authorized"), 1);
  }

  /** @brief A newly started service cannot leave a prior invitation active while waiting for Java. */
  TEST_F(DenbarInstanceLease, UnregisteredRestartWithdrawsOutstandingInvitation) {
    ASSERT_EQ(deliver(command).at("success"), true);
    host.boot = new_id();
    lab.negotiated = false;
    restart();
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(window.is_null());
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(proofs.empty());
    EXPECT_FALSE(lease->available());
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(deletes, 1);
  }

  /** @brief Expiry is enforced without a gateway, including a failed first withdrawal and cold restart. */
  TEST_F(DenbarInstanceLease, ExpiredClientIsRetriedOfflineByOriginalUuidAndNeverRestoresReadiness) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    lease->disconnected();
    now = context.expires;
    fault = "503";
    ASSERT_FALSE(lease->poll());
    ASSERT_EQ(unpairs, 1);
    ASSERT_EQ(clients.size(), 1u);
    EXPECT_EQ(clients.front().at("enabled"), false);
    fault.clear();
    host.boot = new_id();
    restart();
    ASSERT_FALSE(lease->poll());
    EXPECT_TRUE(clients.empty());
    EXPECT_EQ(unpairs, 2);
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(unpairs, 2);
    EXPECT_EQ(deletes, 1);
    EXPECT_TRUE(proofs.empty());
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(closes, 0);
  }

  /** @brief A recheck is not complete unless the next lease could also be safely withdrawn. */
  TEST_F(DenbarInstanceLease, RecheckRejectsPartialLifecycleAndKeepsCleanupRecord) {
    ASSERT_EQ(deliver(command).at("success"), true);
    ASSERT_EQ(deliver(recycle).at("success"), true);
    const auto old = lab.denied;
    lab.denied = {};
    EXPECT_FALSE(recheck());
    EXPECT_FALSE(lease->available());
    EXPECT_FALSE(journal->checkpoint().is_null());
    lab.denied = old;
    EXPECT_TRUE(recheck());
  }

  /** @brief The client stream must keep its original entry owner through run changes. */
  TEST_F(DenbarInstanceLease, ReplacementTransportHasIndependentFrameEvidenceAndRejectsForeignOwner) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    media_state.update({{"idle", false}, {"streams", 1}, {"appId", context.app}, {"appOwner", context.session}, {"runId", new_id()}, {"certificateSha256", context.client}, {"connected", true}, {"frameSent", true}});
    ASSERT_TRUE(lease->poll());
    media_state["runId"] = new_id();
    media_state["frameSent"] = false;
    ASSERT_TRUE(lease->poll());
    ASSERT_EQ(events.size(), 4u);
    EXPECT_EQ(events.at(2).at("payload").at("kind"), "CLIENT_DISCONNECTED");
    EXPECT_EQ(events.at(2).at("payload").at("reason"), "rtsp_slot_replaced");
    EXPECT_EQ(events.at(3).at("payload").at("kind"), "CLIENT_CONNECTED");
    media_state["appOwner"] = new_id();
    media_state["frameSent"] = true;
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(events.size(), 4u);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(closes, 0);
  }

  /** @brief The final admission check must see a live input backend, even if the sampler still reports one. */
  TEST_F(DenbarInstanceLease, BackendFailureDuringContextLookupPreventsPost) {
    lab.context = [&](const auto &, const auto &) {
      media_state["inputInitialized"] = false;
      return context;
    };
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 0);
    EXPECT_TRUE(window.is_null());
  }

  /** @brief A completed report but interrupted result commit must use the durable grant exactly once. */
  TEST_F(DenbarInstanceLease, InterruptedPrepareResultChecksContextInsteadOfPostingAgain) {
    const auto normalized = inbound(command.dump());
    EXPECT_THROW(journal->dispatch(normalized, [](const json &) {
    },
                                   [&](bool replay) -> std::string {
                                     EXPECT_TRUE(lease->execute(normalized, replay).empty());
                                     throw std::runtime_error("interrupted after report");
                                   }),
                 std::runtime_error);
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(journal->last_completed().empty());
    restart();
    command["id"] = new_id();
    EXPECT_EQ(deliver(command).at("success"), true);
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "context"), 2);
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "window_open"), 1);
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(journal->last_completed(), context.command);
  }

  /** @brief Recycled and unresolved commands are distinct. No second recycle may close an entry. */
  TEST_F(DenbarInstanceLease, InterruptedRecycleAndConflictingRecycleCannotRepeatCleanup) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    const auto normalized = inbound(recycle.dump());
    EXPECT_THROW(journal->dispatch(normalized, [](const json &) {
    },
                                   [&](bool replay) -> std::string {
                                     EXPECT_TRUE(lease->execute(normalized, replay).empty());
                                     throw std::runtime_error("interrupted after cleanup");
                                   }),
                 std::runtime_error);
    restart();
    EXPECT_EQ(deliver(recycle).at("success"), true);
    recycle["payload"]["commandId"] = new_id();
    EXPECT_EQ(deliver(recycle).at("reason"), "recycle_conflict");
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(proofs.size(), 1u);
    EXPECT_TRUE(recheck());
  }

  /** @brief Neither a failed launcher nor an unresponsive broker may delay targeted certificate withdrawal. */
  TEST_F(DenbarInstanceGame, BrokerFailureDuringFreezeStillRevokesOriginalClient) {
    lease->attach_game(broker);
    ASSERT_NO_FATAL_FAILURE(launch());
    broker.freeze = [](std::string_view, bool) -> bool {
      throw std::runtime_error("process broker unavailable");
    };
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(clients.empty());
    EXPECT_EQ(closes, 0);
    EXPECT_FALSE(recheck());
    EXPECT_FALSE(lease->available());
  }

  /** @brief Losing an incomplete cleanup acknowledgement must not synchronously publish the report twice. */
  TEST_F(DenbarInstanceLease, FailedWithdrawalHasOneCleanupReportEvenWhenDeliveryThrows) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    fault = "503";
    const auto report = lab.cleanup;
    lab.cleanup = [&](const binding_t &, const cleanup_t &proof) -> bool {
      proofs.emplace_back(proof);
      throw std::runtime_error("no reply");
    };
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(proofs.size(), 1u);
    EXPECT_FALSE(recheck());
    fault.clear();
    lab.cleanup = report;
    EXPECT_TRUE(lease->retry_cleanup());
    EXPECT_EQ(unpairs, 2);
    EXPECT_EQ(proofs.size(), 2u);
    EXPECT_TRUE(recheck());
  }

  /** @brief Unknown media trust at registration, during a lease and during recheck always blocks reuse. */
  TEST_F(DenbarInstanceLease, UnknownTrustCannotBeReportedAsEmptyDuringPollOrRecheck) {
    fault = "list";
    EXPECT_FALSE(lease->announce());
    EXPECT_FALSE(lease->available());
    restart();
    fault.clear();
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    fault = "list";
    EXPECT_FALSE(lease->poll());
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(unpairs, 0);
    fault.clear();
    EXPECT_EQ(deliver(recycle).at("success"), true);
    EXPECT_EQ(unpairs, 1);
    fault = "list";
    EXPECT_FALSE(recheck());
    fault.clear();
    EXPECT_TRUE(recheck());
  }

  /** @brief An exact window deadline is an expiry. A bogus paired identity is never a revocation target. */
  TEST_F(DenbarInstanceLease, ExpiredInvitationAndMalformedUuidCannotAuthorize) {
    context.limit = 1;
    ASSERT_EQ(deliver(command).at("success"), true);
    now += 1000;
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(deliver(recycle).at("success"), true);
    ASSERT_TRUE(recheck());
    next();
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    window["clientUuid"] = "invalid";
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(unpairs, 0);
    EXPECT_EQ(deletes, 1);
    EXPECT_FALSE(lease->available());
    EXPECT_TRUE(events.empty());
  }

  /** @brief Lost reports, unlike confirmed opening, must not result in an invitation to the box. */
  TEST_F(DenbarInstanceLease, WindowReportTransportFailureDoesNotCompletePreparation) {
    lab.report = [](const binding_t &, std::string_view) -> bool {
      throw std::runtime_error("no reply");
    };
    EXPECT_EQ(deliver(command).at("reason"), "window_report_unconfirmed");
    EXPECT_EQ(deletes, 1);
    EXPECT_TRUE(window.is_null());
    EXPECT_EQ(posts, 1);
  }

  /** @brief A storage fault after the broker is armed must freeze the permit and remove only the original trust. */
  TEST_F(DenbarInstanceGame, FailureToPersistProcessEvidenceFreezesAndRevokes) {
    ASSERT_NO_FATAL_FAILURE(deny_writes(R"SQL(CREATE TRIGGER fail BEFORE UPDATE OF state ON host
      WHEN instr(NEW.state,'"gamePid":')!=0 BEGIN SELECT RAISE(ABORT,'unavailable'); END)SQL"));
    lease->attach_game(broker);
    title();
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    int freezes {};
    broker.freeze = [&](std::string_view generation, bool stop) {
      ++freezes;
      EXPECT_EQ(generation, process.generation);
      EXPECT_FALSE(stop);
      return false;
    };
    process = {game_phase_e::running, process.generation, 712, 4321, 0, true};
    media_state.update({{"appId", context.app}, {"appOwner", context.session}});
    EXPECT_FALSE(lease->poll());
    EXPECT_GT(freezes, 0);
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(clients.empty());
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(closes, 0);
    EXPECT_TRUE(events.empty());
  }

  /** @brief A complete local observation that could not be committed cannot be published as verified. */
  TEST_F(DenbarInstanceLease, UnwritableVerifiedCheckpointCannotPublishCompleteCleanup) {
    ASSERT_NO_FATAL_FAILURE(deny_writes(R"SQL(CREATE TRIGGER fail BEFORE UPDATE OF state ON host
      WHEN instr(NEW.state,'"phase":"verified"')!=0 BEGIN SELECT RAISE(ABORT,'unavailable'); END)SQL"));
    ASSERT_EQ(deliver(command).at("success"), true);
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_TRUE(proofs.empty() || !proofs.back().complete());
    EXPECT_NE(journal->checkpoint().at("phase"), "cleaned");
    EXPECT_FALSE(recheck());
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(deletes, 1);
  }

  /** @brief A lost durable cleanup acknowledgement cannot be converted into permission to reuse. */
  TEST_F(DenbarInstanceLease, UnwritableCleanupAcknowledgementCannotEnableRecheck) {
    ASSERT_NO_FATAL_FAILURE(deny_writes(R"SQL(CREATE TRIGGER fail BEFORE UPDATE OF state ON host
      WHEN instr(NEW.state,'"phase":"cleaned"')!=0 BEGIN SELECT RAISE(ABORT,'unavailable'); END)SQL"));
    ASSERT_EQ(deliver(command).at("success"), true);
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(journal->checkpoint().at("phase"), "verified");
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_FALSE(recheck());
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(deletes, 1);
  }

  /** @brief A trigger that declines a command write cannot produce an ACK or reach management. */
  TEST_F(DenbarInstanceLease, IgnoredReceiptCannotStartALease) {
    ASSERT_NO_FATAL_FAILURE(deny_writes("CREATE TRIGGER fail BEFORE INSERT ON commands BEGIN SELECT RAISE(IGNORE); END"));
    EXPECT_THROW(deliver(command), std::runtime_error);
    EXPECT_TRUE(trace.empty());
    EXPECT_EQ(posts, 0);
    EXPECT_TRUE(journal->checkpoint().is_null());
  }

  /** @brief When media is unavailable the offline worker defers withdrawal until the original host returns. */
  TEST_F(DenbarInstanceLease, DisconnectedDuringLocalOutageLeavesOnlyTheOriginalWindowToReconcile) {
    ASSERT_EQ(deliver(command).at("success"), true);
    media_state["status"] = false;
    lease->disconnected();
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(deletes, 0);
    EXPECT_FALSE(lease->available());
    media_state["status"] = true;
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(proofs.empty());
    EXPECT_FALSE(lease->available());
  }

  /** @brief An interrupted DELETE is reconciled by owner and exact absence without repeating the deletion. */
  TEST_F(DenbarInstanceLease, LostDeleteAcrossRestartStillRequiresTargetedUnpairAndIndependentRefusal) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    fault = "window_delete_drop";
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(unpairs, 0);
    EXPECT_TRUE(window.is_null());
    restart();
    fault.clear();
    refused = false;
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(unpairs, 1);
    EXPECT_FALSE(recheck());
    refused = true;
    EXPECT_TRUE(lease->retry_cleanup());
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(recheck());
  }

  /** @brief Retry a failed DELETE only while the exact original window remains visible. */
  TEST_F(DenbarInstanceLease, RejectedDeleteLeavesTheOriginalWindowForAConfirmedRetry) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    fault = "window_delete_refused";
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_TRUE(window.is_object());
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(unpairs, 0);
    EXPECT_FALSE(recheck());
    restart();
    fault.clear();
    EXPECT_TRUE(lease->retry_cleanup());
    EXPECT_TRUE(window.is_null());
    EXPECT_EQ(deletes, 2);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(deletes, 2);
    EXPECT_TRUE(recheck());
  }

  /** @brief An unavailable journal and lost emergency close reply must never promote a prepared session. */
  TEST_F(DenbarInstanceLease, LostEmergencyCloseAfterStorageFailureCannotEnableReuse) {
    ASSERT_NO_FATAL_FAILURE(deny_writes(R"SQL(CREATE TRIGGER fail BEFORE UPDATE OF state ON host
      WHEN instr(NEW.state,'"phase":"opening"')=0 BEGIN SELECT RAISE(ABORT,'unavailable'); END)SQL"));
    fault = "window_delete_drop";
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(journal->checkpoint().at("phase"), "opening");
    EXPECT_TRUE(window.is_null());
    EXPECT_EQ(deletes, 1);
    restart();
    fault.clear();
    EXPECT_FALSE(lease->reconcile());
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_FALSE(lease->available());
  }

  /** @brief A generic 404 from an unavailable route carries no window or certificate evidence. */
  TEST_F(DenbarInstanceLease, GenericNotFoundCannotStandInForWindowClosure) {
    ASSERT_EQ(deliver(command).at("success"), true);
    fault = "generic_404";
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_FALSE(lease->retry_cleanup());
    EXPECT_FALSE(recheck());
    EXPECT_EQ(deletes, 1);
    fault.clear();
    EXPECT_TRUE(lease->retry_cleanup());
    EXPECT_EQ(deletes, 1);
    EXPECT_TRUE(recheck());
  }

  /** @brief Even simultaneous storage and launcher failures leave the media client's identity independently revocable. */
  TEST_F(DenbarInstanceGame, FailedBrokerCannotInterruptEmergencyWithdrawalAfterStorageLoss) {
    ASSERT_NO_FATAL_FAILURE(deny_writes(R"SQL(CREATE TRIGGER fail BEFORE UPDATE OF state ON host
      WHEN instr(NEW.state,'"gamePid":')!=0 BEGIN SELECT RAISE(ABORT,'unavailable'); END)SQL"));
    lease->attach_game(broker);
    title();
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    broker.freeze = [](std::string_view, bool) -> bool {
      throw std::runtime_error("unavailable");
    };
    process = {game_phase_e::running, process.generation, 712, 4321, 0, false};
    media_state.update({{"appId", context.app}, {"appOwner", context.session}});
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(clients.empty());
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(closes, 0);
    EXPECT_TRUE(events.empty());
  }

  /** @brief Kicking the launcher off from another entry cannot consume the local process permit. */
  TEST_F(DenbarInstanceGame, BrokerCannotStartBeforeMediaSelectsThisGameAndSession) {
    int observations {};
    broker.observe = [&] {
      ++observations;
      return process;
    };
    lease->attach_game(broker);
    title();
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    EXPECT_EQ(arms, 1);
    EXPECT_EQ(observations, 0);
    media_state.update({{"appId", context.app}, {"appOwner", new_id()}});
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(observations, 0);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(closes, 0);
    EXPECT_TRUE(events.empty());
  }

  /** @brief An empty desktop underneath a pending launcher is not a game frame. */
  TEST_F(DenbarInstanceGame, ConnectedStreamWithoutGameProcessCannotPublishAFrame) {
    lease->attach_game(broker);
    title();
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    ASSERT_TRUE(lease->poll());
    media_state.update({{"appId", context.app}, {"appOwner", context.session}});
    ASSERT_TRUE(lease->poll());
    media_state.update({{"idle", false}, {"streams", 1}, {"runId", new_id()}, {"certificateSha256", context.client}, {"connected", true}, {"frameSent", true}});
    EXPECT_FALSE(lease->poll());
    EXPECT_TRUE(events.empty());
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(closes, 0);
  }
}  // namespace
#endif

/**
 * @file tests/unit/test_denbar_instance_d1.cpp
 * @brief Verify the manual desktop lifecycle exclusively against local doubles and approved offline traces.
 */
// test includes
#include "../tests_common.h"

#ifdef _WIN32
  // test includes
  #include "../denbar/desktop_transcript.h"
  #include "../denbar/instance_lease_fixture.h"

  // standard includes
  #include <algorithm>
  #include <cstdlib>
  #include <iostream>
  #include <memory>
  #include <set>
  #include <stdexcept>
  #include <utility>

  // local includes
  #include "src/denbar/instance/lease.h"

namespace {
  using namespace denbar::instance;

  /** @brief D1 never enables automatic reuse, a launcher or an online lab transport. */
  class DenbarD1: public testing_support::DenbarInstanceLease {
  protected:
    int freezes {};  ///< Number of successful admission fences on the original session.
    int refusals {};  ///< Independent old-certificate probes performed after persistence.
    std::string reported_uuid;  ///< Lowercase experimental identifier, never reused for management.
    bool frozen {};  ///< Both new connections and input are blocked.
    std::optional<std::int64_t> actual;  ///< Local media observation, independent of the requested maximum.

    /** @brief Configure independent pre-enrollment and a manually held desktop. */
    void SetUp() override {
      DenbarInstanceLease::SetUp();
      bind_desktop();
      lab.manual_review = std::move(lab.cleanup);
      lab.freeze = [&](const binding_t &owner) {
        EXPECT_EQ(owner.command, context.command);
        EXPECT_EQ(owner.session, context.session);
        EXPECT_EQ(owner.attempt, context.terms->attempt);
        trace.emplace_back("freeze");
        if (fault == "freeze_exception") {
          throw std::runtime_error("admission barrier unavailable");
        }
        if (fault == "freeze") {
          return false;
        }
        frozen = true;
        ++freezes;
        if (fault != "stream") {
          media_state["streams"] = 0;
          media_state["connected"] = false;
          media_state["idle"] = true;
        }
        if (fault != "input") {
          media_state["inputsIdle"] = true;
        }
        return true;
      };
      lab.denied = [&](const binding_t &owner) {
        ++refusals;
        return frozen && clients.empty() && window.is_null() && (owner.uuid.empty() || owner.uuid == uuid) && refused;
      };
      lab.report = [&](const binding_t &owner, std::string_view phase) {
        EXPECT_EQ(owner.attempt, context.terms->attempt);
        EXPECT_EQ(owner.session, context.session);
        EXPECT_EQ(owner.command, context.command);
        reported_uuid = owner.uuid;
        if (phase == "revoked") {
          EXPECT_TRUE(frozen && refusals > 0 && clients.empty() && window.is_null());
          EXPECT_EQ(media_state.at("streams"), 0);
          EXPECT_EQ(media_state.at("inputsIdle"), true);
        }
        trace.emplace_back(phase);
        return fault != "report";
      };
    }

    /** @brief Supply only locally known evidence, with an optional shorter observed deadline. */
    reply_t exchange(const std::string &method, const std::string &path, const json &body, const std::string &token) override {
      if (fault == "management_leaf") {
        throw std::runtime_error("wrong management identity");
      }
      if (method == "DELETE" || path == "/api/clients/unpair") {
        EXPECT_TRUE(frozen || fault == "freeze" || fault == "freeze_exception");
      }
      auto reply = DenbarInstanceLease::exchange(method, path, body, token);
      if (reply.status == 201) {
        reply.observed_expiry = actual;
      }
      return reply;
    }

    /** @brief Simulate a uniquely authorized desktop with one live stream and non-idle input. */
    void stream() {
      ASSERT_EQ(deliver(command).at("success"), true);
      pair();
      ASSERT_TRUE(lease->poll());
      media_state.update({{"appId", "7608024"}, {"appOwner", context.session}, {"streams", 1}, {"connected", true}, {"runId", new_id()}, {"certificateSha256", context.client}, {"frameSent", true}, {"inputsIdle", false}, {"idle", false}});
      ASSERT_TRUE(lease->poll());
      ASSERT_EQ(events.size(), 2u);
    }
  };

  /** @brief Each new query has a new identity and can only consume its own current response. */
  TEST_F(DenbarD1, PollsTheOriginalCommandOncePerMonotonicSecond) {
    EXPECT_THROW(desktop_queries_t("bad", context.session), std::invalid_argument);
    desktop_queries_t queries(context.command, context.session);
    const auto first = queries.due(0);
    ASSERT_TRUE(first);
    EXPECT_TRUE(ulid(first->id));
    EXPECT_EQ(first->command, context.command);
    EXPECT_EQ(first->session, context.session);
    EXPECT_FALSE(queries.due(999));
    const auto second = queries.due(1000);
    ASSERT_TRUE(second);
    EXPECT_NE(first->id, second->id);
    EXPECT_FALSE(queries.accept(first->id));
    EXPECT_TRUE(queries.accept(second->id));
    EXPECT_FALSE(queries.accept(second->id));
    EXPECT_TRUE(queries.due(2000));
    EXPECT_FALSE(queries.due(2001));
    queries.close();
    EXPECT_FALSE(queries.due(3000));
  }

  /** @brief Freeze and revoke before recycle, then verify closed while keeping the host held. */
  TEST_F(DenbarD1, WithdrawsOnDirectiveBeforeRecycleAndKeepsTerminalHeld) {
    actual = now + 60000;
    context.terms->window_limit = now + 119999;
    stream();
    EXPECT_EQ(ttl, 119);
    EXPECT_EQ(journal->checkpoint().at("deadline"), *actual);
    ASSERT_TRUE(lease->apply(update(desktop_action_e::hold, false)));
    ASSERT_TRUE(lease->apply(update(desktop_action_e::revoke)));
    EXPECT_TRUE(frozen);
    EXPECT_EQ(freezes, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(closes, 0);
    EXPECT_EQ(trace.back(), "revoked");
    const auto withdrawn = journal->checkpoint();
    EXPECT_EQ(withdrawn.at("connected"), false);
    ASSERT_TRUE(withdrawn.contains("lastMediaEvents"));
    const auto &evidence = withdrawn.at("lastMediaEvents");
    for (const auto *kind : {"CLIENT_CONNECTED", "FIRST_FRAME", "CLIENT_DISCONNECTED"}) {
      EXPECT_EQ(evidence.at(kind).at("sessionId"), context.session);
      EXPECT_EQ(evidence.at(kind).at("runId"), media_state.at("runId"));
      EXPECT_EQ(evidence.at(kind).at("ts"), now);
    }
    EXPECT_EQ(evidence.at("CLIENT_CONNECTED").at("reason"), "enet_control");
    EXPECT_EQ(evidence.at("FIRST_FRAME").at("reason"), "complete_video_send");
    EXPECT_EQ(evidence.at("CLIENT_DISCONNECTED").at("reason"), "withdrawal_verified");
    EXPECT_EQ(events.size(), 2u);
    EXPECT_TRUE(lease->apply(update(desktop_action_e::revoke)));
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "revoked"), 1);
    EXPECT_EQ(deliver(recycle).at("success"), true);
    EXPECT_EQ(deliver(recycle).at("success"), true);
    EXPECT_EQ(closes, 1);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_TRUE(lease->apply(update(desktop_action_e::closed)));
    EXPECT_TRUE(lease->apply(update(desktop_action_e::closed)));
    EXPECT_FALSE(lease->available());
    EXPECT_FALSE(recheck());
    EXPECT_EQ(journal->checkpoint().at("terminal"), true);
    EXPECT_EQ(journal->checkpoint().at("lastMediaEvents"), evidence);
    EXPECT_EQ(lease->execute(envelope("cmd.restore", {{"commandId", new_id()}}), false), "unsupported_command");
  }

  /** @brief A passive disconnect is reported once and cannot be relabeled by the later withdrawal. */
  TEST_F(DenbarD1, PreservesPassiveDisconnectSourceAcrossWithdrawal) {
    stream();
    now += 500;
    media_state["connected"] = false;
    media_state["streams"] = 0;
    ASSERT_TRUE(lease->poll());
    ASSERT_EQ(events.size(), 3u);
    EXPECT_EQ(events.back().at("payload").at("kind"), "CLIENT_DISCONNECTED");
    EXPECT_EQ(events.back().at("ts"), now);
    now += 500;
    ASSERT_TRUE(lease->apply(update(desktop_action_e::revoke)));
    EXPECT_EQ(events.size(), 3u);
    const auto closed = journal->checkpoint();
    ASSERT_TRUE(closed.contains("lastMediaEvents"));
    const auto &disconnect = closed.at("lastMediaEvents").at("CLIENT_DISCONNECTED");
    EXPECT_EQ(disconnect.at("ts"), now - 500);
    EXPECT_EQ(disconnect.at("reason"), "enet_control");
    EXPECT_EQ(disconnect.at("sessionId"), context.session);
    EXPECT_EQ(disconnect.at("runId"), media_state.at("runId"));
  }

  /** @brief An unconfirmed withdrawal must not let a command close an entry or succeed. */
  TEST_F(DenbarD1, RejectsEarlyRecycleAndUnconfirmedOldCertificate) {
    stream();
    EXPECT_FALSE(lease->apply(update(desktop_action_e::closed)));
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(closes, 0);
    refused = false;
    EXPECT_FALSE(lease->apply(update(desktop_action_e::revoke)));
    EXPECT_EQ(trace.back(), "failed");
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(closes, 0);
    EXPECT_FALSE(lease->apply(update(desktop_action_e::closed)));
  }

  /** @brief A null authority UUID never hides a handshake racing the original window deletion. */
  TEST_F(DenbarD1, NullRevokeReconcilesRacingHandshake) {
    ASSERT_EQ(deliver(command).at("success"), true);
    fault = "race";
    EXPECT_TRUE(lease->apply(update(desktop_action_e::revoke, false)));
    EXPECT_EQ(unpairs, 1);
    EXPECT_TRUE(clients.empty());
    EXPECT_EQ(journal->checkpoint().at("uuid"), uuid);
    EXPECT_EQ(trace.back(), "revoked");
    EXPECT_FALSE(lease->apply(update(desktop_action_e::hold, false)));
  }

  /** @brief Failure reports do not release the lease or cause a second app close. */
  TEST_F(DenbarD1, FailedWithdrawalRetriesOnlyTheBoundClient) {
    stream();
    for (const auto issue : {"503", "status_false"}) {
      fault = issue;
      EXPECT_FALSE(lease->apply(update(desktop_action_e::revoke)));
      EXPECT_EQ(trace.back(), "failed");
      EXPECT_EQ(closes, 0);
      ASSERT_EQ(clients.size(), 1u);
      EXPECT_EQ(clients.front().at("uuid"), uuid);
      EXPECT_EQ(deletes, 1);
    }
    fault.clear();
    EXPECT_TRUE(lease->apply(update(desktop_action_e::revoke)));
    EXPECT_EQ(unpairs, 3);
    EXPECT_TRUE(clients.empty());
    EXPECT_EQ(deletes, 1);
    save = std::nullopt;
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_EQ(closes, 0);
    EXPECT_FALSE(lease->apply(update(desktop_action_e::closed)));
  }

  /** @brief A host probe failure must not precede the admission fence or resurrect the grant on restart. */
  TEST_F(DenbarD1, FencesBeforeInspectingTheHostAndPersistsWithdrawalIntent) {
    stream();
    const auto revoke = update(desktop_action_e::revoke);
    lease = std::make_unique<lease_t>(*journal, media, lab, [&]() -> host_t {
      EXPECT_TRUE(frozen);
      EXPECT_TRUE(journal->checkpoint().value("admissionFrozen", false));
      throw std::runtime_error("host observation unavailable");
    },
                                      [&] {
                                        return now;
                                      });
    EXPECT_FALSE(lease->apply(revoke));
    EXPECT_TRUE(frozen);
    EXPECT_EQ(freezes, 1);
    EXPECT_EQ(unpairs, 0);
    EXPECT_EQ(deletes, 0);
    EXPECT_EQ(closes, 0);
    restart();
    EXPECT_FALSE(lease->reconcile());
    EXPECT_FALSE(lease->available());
    EXPECT_TRUE(lease->apply(revoke));
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(posts, 1);
  }

  /** @brief Missing independent denial proof keeps a successfully removed client in review. */
  TEST_F(DenbarD1, LostCertificateProbeRequiresIndependentProofWithoutAnotherUnpair) {
    stream();
    auto denied = std::move(lab.denied);
    lab.denied = [](const binding_t &) -> bool {
      throw std::runtime_error("old certificate observation unavailable");
    };
    EXPECT_FALSE(lease->apply(update(desktop_action_e::revoke)));
    EXPECT_EQ(trace.back(), "failed");
    EXPECT_TRUE(frozen);
    EXPECT_TRUE(clients.empty());
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(closes, 0);
    EXPECT_FALSE(lease->available());
    lab.denied = std::move(denied);
    ASSERT_TRUE(lease->apply(update(desktop_action_e::revoke)));
    EXPECT_EQ(trace.back(), "revoked");
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(deletes, 1);
  }

  /** @brief Isolate every failed prerequisite in a fresh journal. */
  class DenbarD1Admission: public DenbarD1, public ::testing::WithParamInterface<std::string> {};

  /** @brief Missing, altered or expired approval cannot cross the management boundary. */
  TEST_P(DenbarD1Admission, RefusesBeforePost) {
    fault = GetParam();
    if (fault == "both_absent") {
      context.terms.reset();
      host.registration.reset();
      lab.report = [](const binding_t &, std::string_view) {
        return true;
      };
    } else if (fault == "terms") {
      context.terms.reset();
    } else if (fault == "registration") {
      host.registration.reset();
    } else if (fault == "profile") {
      context.terms->profile = "unknown";
    } else if (fault == "unregistered") {
      host.registration->profile.clear();
    } else if (fault == "attempt") {
      context.terms->attempt = "not-ulid";
    } else if (fault == "lease") {
      context.lease = "not-ulid";
    } else if (fault == "old_boot") {
      context.boot = new_id();
    } else if (fault == "boot_format") {
      host.boot = context.boot = "short";
    } else if (fault == "source") {
      context.source = host.address;
    } else if (fault == "other_client") {
      context.client = std::string(64, 'a');
    } else if (fault == "same_leaf") {
      host.certificate = std::string(64, 'B');
      media_state["mediaSha256"] = host.certificate;
    } else if (fault == "uppercase") {
      host.registration->client = context.client = std::string(64, 'B');
    } else if (fault == "wrong_api") {
      host.http_port = 47990;
      media_state["httpPort"] = 47990;
    } else if (fault == "short_window") {
      context.terms->window_limit = now + 999;
    } else if (fault == "short_lease") {
      context.expires = now + 999;
    } else if (fault == "timeout") {
      context.terms->prepare_deadline = now;
    } else if (fault == "extended") {
      context.terms->prepare_deadline = now + 90001;
    } else if (fault == "no_fence") {
      lab.freeze = {};
    } else if (fault == "automatic") {
      lab.cleanup = std::move(lab.manual_review);
    }
    EXPECT_EQ(deliver(command).at("success"), false);
    EXPECT_EQ(posts, 0);
    EXPECT_TRUE(window.is_null() && clients.empty() && events.empty());
  }

  INSTANTIATE_TEST_SUITE_P(Offline, DenbarD1Admission, ::testing::Values("terms", "registration", "profile", "unregistered", "attempt", "lease", "old_boot", "boot_format", "source", "other_client", "same_leaf", "uppercase", "wrong_api", "short_window", "short_lease", "timeout", "extended", "no_fence", "automatic", "management_leaf", "csrf", "both_absent"));

  /** @brief An unregistered host, an unusable enrollment or a missing fence cannot advertise D1 capacity. */
  TEST_F(DenbarD1, OnlyAnnouncesWhenLocalAdmissionIsEnrolled) {
    ASSERT_TRUE(lease->announce());
    const auto original = host.registration;
    host.registration.reset();
    EXPECT_FALSE(lease->announce());
    host.registration = original;
    host.registration->profile.clear();
    EXPECT_FALSE(lease->announce());
    host.registration = original;
    host.registration->client = std::string(64, 'a');
    EXPECT_FALSE(lease->announce());
    host.registration = original;
    lab.freeze = {};
    EXPECT_FALSE(lease->announce());
    EXPECT_EQ(posts, 0);
  }

  /** @brief An older manual checkpoint without an attempt cannot be promoted into this audit. */
  TEST_F(DenbarD1, UnboundManualCheckpointCannotConfirmRecycle) {
    ASSERT_EQ(deliver(command).at("success"), true);
    auto old = journal->checkpoint();
    old.erase("attempt");
    journal->checkpoint(old);
    restart();
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_TRUE(proofs.empty());
    EXPECT_EQ(closes, 0);
    EXPECT_FALSE(lease->available());
  }

  /** @brief Isolate proof failures after a stream has started. */
  class DenbarD1Withdrawal: public DenbarD1, public ::testing::WithParamInterface<std::string> {};

  /** @brief A changed binding, stale boot, missing fence or incomplete proof keeps the host isolated. */
  TEST_P(DenbarD1Withdrawal, DoesNotCompleteOnAmbiguousEvidence) {
    stream();
    fault = GetParam();
    auto directive = update(desktop_action_e::revoke);
    if (fault == "attempt") {
      directive.owner.attempt = new_id();
    } else if (fault == "wrong_uuid") {
      directive.owner.uuid = "unknown";
    } else if (fault == "generation") {
      media_state["generation"] = new_id();
    } else if (fault == "storage") {
      media_state["persistent"] = false;
    } else if (fault == "startup") {
      host.boot = new_id();
    } else if (fault == "late") {
      directive = update(desktop_action_e::hold, false);
      ++directive.expires;
    }
    EXPECT_FALSE(lease->apply(directive));
    EXPECT_TRUE(frozen || fault == "freeze" || fault == "freeze_exception" || fault == "generation" || fault == "startup");
    EXPECT_FALSE(journal->checkpoint().value("revokedConfirmed", false));
    EXPECT_EQ(deliver(recycle).at("success"), false);
    EXPECT_FALSE(lease->available());
    EXPECT_EQ(closes, 0);
    EXPECT_FALSE(lease->apply(update(desktop_action_e::closed)));
    if (fault == "wrong_uuid" || fault == "generation" || fault == "attempt" || fault == "startup" || fault == "late") {
      EXPECT_EQ(unpairs, 0);
      EXPECT_EQ(deletes, 0);
    }
  }

  INSTANTIATE_TEST_SUITE_P(Offline, DenbarD1Withdrawal, ::testing::Values("attempt", "wrong_uuid", "generation", "storage", "startup", "late", "freeze", "freeze_exception", "input", "stream", "management_leaf", "report", "list", "window_delete_refused"));

  /** @brief A restart cannot change a bound attempt or any deadline through a fresh context. */
  TEST_F(DenbarD1, RecoveryRequiresOriginalTermsAndCurrentBoot) {
    ASSERT_EQ(deliver(command).at("success"), true);
    restart();
    const auto original = context;
    context.terms->attempt = new_id();
    EXPECT_FALSE(lease->reconcile());
    context = original;
    ++context.terms->prepare_deadline;
    EXPECT_FALSE(lease->reconcile());
    context = original;
    ++context.terms->window_limit;
    EXPECT_FALSE(lease->reconcile());
    context = original;
    context.terms.reset();
    EXPECT_FALSE(lease->reconcile());
    context = original;
    EXPECT_TRUE(lease->reconcile());
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(journal->checkpoint().at("attempt"), context.terms->attempt);
  }

  /** @brief An isolated invitation remains bounded by the original absolute deadline. */
  TEST_F(DenbarD1, InvalidHoldCannotLeaveAnIndefiniteInvitation) {
    ASSERT_EQ(deliver(command).at("success"), true);
    auto changed = update(desktop_action_e::hold, false);
    ++changed.expires;
    EXPECT_FALSE(lease->apply(changed));
    EXPECT_TRUE(frozen);
    EXPECT_EQ(deletes, 0);
    now = journal->checkpoint().at("deadline");
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(window.is_null());
  }

  /** @brief The observed expiration is an upper bound. A media process cannot grant extra time. */
  TEST_F(DenbarD1, RejectsExcessWindow) {
    context.expires = now + 1999;
    actual = now + 1001;
    EXPECT_EQ(deliver(command).at("reason"), "window_unconfirmed");
    EXPECT_EQ(ttl, 1);
    EXPECT_EQ(deletes, 1);
    EXPECT_TRUE(frozen && window.is_null());
  }

  /** @brief Eligibility may change between the local POST and the durable confirmation. */
  TEST_F(DenbarD1, RejectsReceiptAtTheBoundPreparationDeadline) {
    context.terms->prepare_deadline = now + 1500;
    lab.report = [&](const binding_t &, std::string_view) {
      now = context.terms->prepare_deadline;
      return true;
    };
    EXPECT_EQ(deliver(command).at("reason"), "window_report_unconfirmed");
    EXPECT_TRUE(frozen && window.is_null());
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(deletes, 1);
  }

  /** @brief Mid-handshake loss of enrollment must not authorize a previously valid pre-registered client. */
  TEST_F(DenbarD1, ChangedHostRegistrationCannotAuthorize) {
    ASSERT_EQ(deliver(command).at("success"), true);
    pair();
    host.registration->client = std::string(64, 'c');
    EXPECT_FALSE(lease->poll());
    EXPECT_EQ(std::count(trace.begin(), trace.end(), "authorized"), 0);
    EXPECT_TRUE(frozen);
  }

  /** @brief The media store uses uppercase hexadecimal. Only the D1 report and its reply use lowercase. */
  TEST_F(DenbarD1, KeepsOriginalClientUuidForTargetedUnpair) {
    ASSERT_EQ(deliver(command).at("success"), true);
    uuid = "00112233-4455-6677-8899-AABBCCDDEEFF";
    pair();
    EXPECT_TRUE(lease->poll());
    EXPECT_EQ(reported_uuid, "00112233-4455-6677-8899-aabbccddeeff");
    EXPECT_EQ(journal->checkpoint().at("uuid"), uuid);
    auto malformed = update(desktop_action_e::revoke);
    malformed.owner.uuid = uuid;
    EXPECT_FALSE(lease->apply(malformed));
    EXPECT_EQ(unpairs, 0);
    EXPECT_TRUE(lease->apply(update(desktop_action_e::revoke)));
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(reported_uuid, "00112233-4455-6677-8899-aabbccddeeff");
    EXPECT_EQ(journal->checkpoint().at("uuid"), uuid);
    auto invalid = malformed.owner;
    invalid.uuid = "short";
    EXPECT_THROW(invalid.for_authority(), std::invalid_argument);
  }

  /** @brief Scope a dropped or conflicting POST to its original window, without retries or extensions. */
  TEST_F(DenbarD1, AmbiguousPostReconcilesSameWindowOnce) {
    fault = "lost";
    EXPECT_EQ(deliver(command).at("reason"), "window_unconfirmed");
    command["id"] = new_id();
    EXPECT_EQ(deliver(command).at("reason"), "window_unconfirmed");
    EXPECT_TRUE(frozen && window.is_null());
    EXPECT_EQ(posts, 1);
    EXPECT_GT(reads, 0);
    EXPECT_EQ(deletes, 1);
  }

  /** @brief Consume one complete independent projection with its own SQLite database and media state. */
  class DenbarDesktopReplay: public DenbarD1, public ::testing::WithParamInterface<int> {
  protected:
    testing_support::desktop_transcript_t script;  ///< In-memory rows for this case.
    channel_t channel;  ///< Native v1 registration and heartbeat policy.
    std::optional<desktop_queries_t> queries;  ///< Only after a durable preparation receipt.
    pending_command_t pending;  ///< Deferred effect awaiting the first approved context.
    std::string branch;  ///< Name used only to inject external conditions.
    std::string hello_id;  ///< Fixture request linked to the real locally generated greeting.
    std::string health_id;  ///< Latest health on this connection.
    std::string heartbeat_id;  ///< Outstanding native heartbeat.
    std::int64_t health_at {};  ///< Last valid health UTC.
    std::int64_t evidence_at {};  ///< Last accepted evidence UTC.
    std::int64_t tick {};  ///< Monotonic poll clock, independent of compressed fixture UTC.
    bool eligible {};  ///< Admission requires both current evidence and operator eligibility.
    bool operator_enabled {true};  ///< First-click negative control for J1.
    bool prepared {};  ///< Durable window receipt and successful command completion.
    bool authorized {};  ///< Unique enabled client confirmed.
    bool revoked {};  ///< Durable receipt for proven withdrawal.
    bool recycled {};  ///< Entry and residual checks complete.
    bool terminal {};  ///< Closed without becoming eligible for another session.
    int prepares {};  ///< Count actual execution attempts, excluding redelivery.

    /** @brief Apply the approved synthetic lab registry before inspecting the branch under test. */
    void load(const json &record) {
      branch = record.at("case");
      script.rows = record.at("steps");
      const auto &enrollment = record.at("registration");
      host.asset = "LAB.WIN.01";
      host.boot = enrollment.at("boot");
      host.host = "media-win-01";
      host.address = "192.0.2.31";
      host.source = "192.0.2.77";
      host.desktop = "desktop-test-1";
      host.certificate = enrollment.at("server");
      host.registration->client = enrollment.at("client");
      uuid = enrollment.at("uuid");
      script.check(ulid(host.boot) && !fingerprint(host.certificate).empty() && !fingerprint(host.registration->client).empty() && host.certificate != host.registration->client && uuid.find_first_not_of("0123456789abcdef-") == uuid.npos);
      media_state["hostId"] = host.host;
      media_state["mediaSha256"] = fingerprint(host.certificate);
      operator_enabled = branch != "j1-two-clicks";
      if (branch == "revoke-unknown") {
        fault = "503";
      }
      lab.evidence = [&](const host_t &observed, const json &state) {
        return eligible && now >= health_at && now - health_at < 15000 && now >= evidence_at && now - evidence_at < 15000 &&
               observed.boot == host.boot && state.at("mediaSha256") == fingerprint(host.certificate);
      };
      lab.report = [&](const binding_t &binding, std::string_view phase) {
        return report(binding, phase);
      };
    }

    /** @brief Register through the actual v1 channel, mapping independently generated IDs by their original requests. */
    void register_host() {
      const json inventory {{"assetId", host.asset}, {"privateIp", host.address}, {"gpuModel", "Synthetic GPU"}, {"instanceVersion", "test-1"}, {"games", json::array({{{"gameId", "LAB_DESKTOP"}, {"version", host.desktop}}})}};
      auto greeting = channel.hello(inventory, journal->last_completed());
      const auto request = script.notification("hello", decode(outbound(greeting)).at("payload"));
      hello_id = request.at("id");
      auto response = script.response(request, 0);
      response["re"] = greeting.at("id");
      channel.reply(response);
      script.check(channel.ready());
      script.decide("accept");
      script.notification("event", {{"kind", "SELF_CHECK_PASSED"}});
      now = request.at("ts");
    }

    /** @brief Produce the telemetry snapshot on the native monotonic channel and remember its wire correlation. */
    void health() {
      const auto at = script.time(script.row().at("frame").at("ts"));
      const bool running = operator_enabled;
      const json metrics {{"sunshineRunning", running}, {"gameProcess", nullptr}, {"clientConnected", false}, {"gpuTemperatureC", 45}, {"gpuUtilizationPercent", 10}};
      const auto generated = channel.tick(at - now, metrics);
      const auto snapshot = std::ranges::find_if(generated, [](const auto &frame) {
        return frame.at("type") == "health";
      });
      script.check(snapshot != generated.end() && generated.front().at("type") == "ping");
      heartbeat_id = generated.front().at("id");
      health_id = script.notification("health", decode(outbound(*snapshot)).at("payload")).at("id");
      health_at = at;
      eligible = false;
    }

    /** @brief Acknowledging evidence does not by itself create available capacity. */
    void evidence() {
      const auto request = script.read("peer", "lab.hostEvidence");
      script.check(script.valid_request(request));
      const auto &body = request.at("payload");
      const bool linked = body.at("healthId") == health_id;
      script.check(linked == !script.row().contains("requires") && (linked || script.row().at("requires") == "unrelated_health"));
      host.media_running = operator_enabled && branch != "host-offline";
      const json expected {{"assetId", host.asset}, {"bootId", host.boot}, {"helloId", hello_id}, {"healthId", body.at("healthId")}, {"hostId", host.host}, {"address", host.address}, {"httpPort", host.http_port}, {"httpsPort", host.https_port}, {"certificateSha256", host.certificate}, {"mediaRunning", host.media_running}, {"activeDesktop", true}, {"capturable", host.captured}, {"storeWritable", true}, {"residue", "clear"}, {"gameId", "LAB_DESKTOP"}, {"entryType", "desktop"}, {"appId", "7608024"}, {"version", host.desktop}, {"profile", host.registration->profile}};
      script.check(ulid(body.at("healthId").get<std::string>()) && body == expected);
      now = request.at("ts");
      script.check(now >= health_at && now - health_at < 15000);
      script.decide(!linked ? "mismatch" : host.media_running ? "accept" :
                                                                "no_capacity");
      const auto response = script.response(request, linked ? 0 : 3001);
      script.check(!linked || response.at("payload") == json::object());
      evidence_at = now;
      eligible = linked && operator_enabled && host.media_running;
      // A negative receipt must remain unavailable, even if a stale local observation still looks idle.
      if (eligible || !linked) {
        script.check(lease->announce() == eligible);
      } else {
        script.check(!host.media_running && posts == 0);
      }
      script.decide(!linked ? "deny" : eligible ? "accept" :
                                                  "no_capacity");
    }

    /** @brief A ping cannot renew evidence or issue a target. */
    void heartbeat() {
      const auto request = script.notification("ping", json::object(), "idle");
      auto reply = script.response(request, 0);
      reply["re"] = heartbeat_id;
      const auto previous = evidence_at;
      channel.reply(reply);
      script.check(channel.ready() && evidence_at == previous && !posts && !prepares);
      script.decide("accept");
    }

    /** @brief Record the original receipt before allowing a context lookup or entry close. */
    void receive_command(bool prepare) {
      auto message = script.read("java", prepare ? "cmd.prepare" : "cmd.recycle");
      now = message.at("ts");
      if (prepare) {
        script.check(channel.ready() && lab.evidence(host, media_state) && operator_enabled && !prepares && !queries && !pending);
        script.check(message.at("payload").at("gameId") == "LAB_DESKTOP" && message.at("payload").at("pin").get<std::string>().starts_with("0"));
        command = message;
      } else {
        script.check(script.row().at("requires") == "acl_removed" && revoked && frozen && clients.empty() && !recycled && message.at("payload").at("sessionId") == context.session);
        recycle = message;
      }
      script.decide(prepare ? "accept" : "close_entry");
      auto work = journal->accept(message, [&](const json &receipt) {
        script.check(journal->unfinished());
        const auto ack = script.notification("cmd.ack", receipt);
        const auto at = script.time(ack.at("ts"));
        script.check(at >= now && at - now < 5000);
      },
                                  [this, prepare, message](bool replay) {
                                    script.check(!replay);
                                    prepares += prepare;
                                    return lease->execute(message, replay);
                                  });
      if (prepare) {
        pending = std::move(work);
        queries.emplace(message.at("payload").at("commandId"), message.at("payload").at("sessionId"));
      } else {
        const auto result = work();
        script.check(result.at("success") == true && proofs.size() == 1 && proofs.front().complete() && closes <= 1);
        script.notification("cmd.result", result);
        recycled = true;
      }
    }

    /** @brief Compare the next expected stage with the actual policy report. */
    bool report(const binding_t &binding, std::string_view phase);
    /** @brief Consume the next context result and apply it to the native lease immediately. */
    void query();
    /** @brief Check the first local report, an authorization, or an injected negative peer frame. */
    void pairing();
    /** @brief Drive the native media poll using an isolated local handshake or frame observation. */
    void media_event();
    /** @brief Route actions without using the expected outcome as an input. */
    void run();
    pending_command_t pending_duplicate_;  ///< Deferred retransmission never executes a second effect.
  };

  bool DenbarDesktopReplay::report(const binding_t &binding, std::string_view phase) {
    if (script.ended()) {
      // The last unconfirmed retry in the failure branch has no invented Java receipt.
      script.check(phase == "failed" && frozen && !revoked && fault == "503");
      return false;
    }
    const std::string step(phase);
    auto body = script.correlations(binding);
    body["phase"] = step;
    if (phase == "window_open") {
      script.check(posts == 1 && !prepared && !authorized && journal->checkpoint().at("phase") == "reporting" && binding.deadline == actual && window.at("status") == "waiting");
      body["windowExpiresAt"] = binding.deadline;
    } else if (phase == "authorized") {
      script.check(prepared && !authorized && binding.uuid == uuid && clients.size() == 1 && !frozen);
      body.update({{"clientUuid", binding.uuid}, {"clientCertificateSha256", host.registration->client}, {"paired", window.at("status") == "paired"}, {"unique", clients.size() == 1}, {"enabled", clients.front().at("enabled")}, {"direct", clients.front().contains("directDesktopOrigin")}});
    } else if (phase == "revoked") {
      script.check(frozen && !revoked && !recycled && refusals > 0 && journal->checkpoint().at("withdrawn") == true);
      body.update({{"clientUuid", binding.uuid.empty() ? json(nullptr) : json(binding.uuid)}, {"windowClosed", window.is_null()}, {"clientAbsent", clients.empty()}, {"oldCertificateDenied", refused}, {"persisted", media_state.at("persistent")}, {"streamStopped", media_state.at("streams") == 0 && media_state.at("connected") == false}, {"inputStopped", media_state.at("inputsIdle")}});
    } else {
      script.check(phase == "failed" && frozen && !revoked && !clients.empty() && unpairs == 1);
      body["reason"] = "revoke_unconfirmed";
    }
    const auto request = script.notification("lab.pairingReport", body, phase == "failed" ? "quarantined" : "accept");
    script.check(script.valid_request(request) && script.time(request.at("ts")) >= now);
    if (script.type() == "cmd.prepare") {
      const auto repeated = script.read("java", "cmd.prepare");
      script.check(!prepared && phase == "window_open" && repeated.at("payload") == command.at("payload") && repeated.at("id") != command.at("id"));
      // Deliver before the first policy task returns. The duplicate is deferred and may never post.
      auto duplicate = journal->accept(repeated, [&](const json &receipt) {
        script.check(receipt.at("commandId") == binding.command && journal->unfinished());
      },
                                       [&](bool) -> std::string {
                                         script.check(false);
                                         return "unexpected_execution";
                                       });
      pending_duplicate_ = std::move(duplicate);
      script.check(posts == 1 && prepares == 1 && journal->checkpoint().at("deadline") == binding.deadline);
      script.decide("one_window");
      script.check(script.ended());
      return false;
    }
    const auto receipt = script.response(request, 0);
    const json acknowledged {{"commandId", binding.command}, {"sessionId", binding.session}, {"phase", step}};
    script.check(receipt.at("payload") == acknowledged);
    now = receipt.at("ts");
    script.decide("accept");
    if (!script.ended() && script.type() == "lab.pairingReport" && phase == "window_open" && script.row().at("frame").at("id") == request.at("id")) {
      script.check(script.read("peer", "lab.pairingReport", true) == request);
      script.decide("replay");
      script.check(script.response(request, 0, true) == receipt && posts == 1 && journal->checkpoint().at("deadline") == binding.deadline);
      script.decide("replay");
    }
    return true;
  }

  void DenbarDesktopReplay::query() {
    script.check(queries.has_value() && !terminal);
    const auto fresh = queries->due(tick);
    // Repeated periodic polls are omitted from the package. Each retained poll consumes a fresh local tick.
    tick += 1000;
    const auto request = script.read("peer", "lab.prepareContext");
    script.check(fresh.has_value());
    if (!script.valid_request(request)) {
      script.check(!posts);
      script.decide("malformed");
      return;
    }
    const json keys {{"commandId", fresh->command}, {"sessionId", fresh->session}};
    script.check(request.at("payload") == keys);
    const bool current = !script.row().contains("requires");
    if (!current) {
      script.check(script.row().at("requires") == "superseded_connection");
    }
    script.decide(current ? "accept" : "deny");
    const auto response = script.response(request, current ? 0 : 1001);
    script.check(queries->accept(fresh->id));
    if (!current) {
      script.check(!posts);
      script.decide("deny");
      return;
    }
    now = response.at("ts");
    const auto &body = response.at("payload");
    const auto &action = body.at("directive");
    script.check(body.at("commandId") == fresh->command && body.at("sessionId") == fresh->session && body.at("entryType") == "desktop" && body.at("bootId") == host.boot);
    if (action == "prepare") {
      script.check(pending && !prepares && !prepared && body.size() == 18 && ulid(body.at("leaseId").get<std::string>()) && ulid(body.at("attemptId").get<std::string>()));
      context = {fresh->command, fresh->session, body.at("leaseId"), host.boot, body.at("assetId"), body.at("hostId"), host.tester, body.at("sourceIpv4"), body.at("clientCertificateSha256"), body.at("gameId"), body.at("entryType"), body.at("appId"), body.at("version"), script.time(body.at("expiresAt")), 120};
      context.terms = desktop_terms_t {body.at("attemptId"), body.at("profile"), script.time(body.at("prepareDeadlineAt")), script.time(body.at("windowLimitAt"))};
      script.check(context.asset == host.asset && context.host == host.host && context.source == host.source && context.client == host.registration->client && context.game == "LAB_DESKTOP" && context.app == "7608024" && context.version == host.desktop && context.terms->profile == host.registration->profile && now < context.terms->prepare_deadline && now < context.terms->window_limit && now < context.expires);
      script.decide("accept");
      return;
    }
    script.check(prepared && body.size() == 8 && (action == "hold" || action == "revoke" || action == "closed"));
    const auto decision = action == "hold" ? desktop_action_e::hold : action == "revoke" ? desktop_action_e::revoke :
                                                                                           desktop_action_e::closed;
    const auto client = decision == desktop_action_e::hold || body.at("clientUuid").is_null() ? "" : body.at("clientUuid").get<std::string>();
    const auto expires = decision == desktop_action_e::hold ? script.time(body.at("expiresAt")) : 0;
    const desktop_update_t update {decision, {body.at("commandId"), body.at("sessionId"), body.at("leaseId"), body.at("bootId"), body.at("entryType"), client, 0, body.at("attemptId")}, expires};
    script.decide("accept");
    const auto applied = lease->apply(update);
    if (decision == desktop_action_e::revoke) {
      script.check(frozen && !closes && !lease->available() && applied == (fault != "503"));
      revoked = applied;
    } else if (decision == desktop_action_e::closed) {
      script.check(applied && revoked && recycled && journal->checkpoint().at("terminal") == true && !lease->available());
      terminal = true;
      queries->close();
    } else {
      script.check(applied && posts == 1 && !revoked);
    }
  }

  void DenbarDesktopReplay::pairing() {
    const auto &expected = script.row().at("frame");
    if (!script.valid_request(expected)) {
      script.read("peer", "lab.pairingReport");
      script.check(!authorized && !prepared && !posts);
      script.decide("malformed");
      return;
    }
    const auto &body = expected.at("payload");
    if (body.at("phase") == "window_open") {
      script.check(!prepared && !posts && pending && queries);
      // The fixture observes a shorter window on its simulated local media host, never a renewed limit.
      constexpr std::int64_t local_open = 1797897602000;
      script.check(now <= local_open);
      now = local_open;
      actual = now + 60000;
      const auto seconds = std::min<std::int64_t>(120, (std::min(context.terms->window_limit, context.expires) - now) / 1000);
      const auto result = std::exchange(pending, {})();
      script.check(ttl == seconds && posts == 1 && !journal->unfinished());
      if (pending_duplicate_) {
        script.check(result.at("success") == false && result.at("reason") == "window_report_unconfirmed" && pending_duplicate_() == result && posts == 1 && prepares == 1);
        return;
      }
      script.check(result.at("success") == true && journal->checkpoint().at("phase") == "waiting" && !authorized);
      if (!script.ended()) {
        const auto reported = script.notification("cmd.result", result);
        script.check(script.time(reported.at("ts")) >= now && script.time(reported.at("ts")) < context.terms->prepare_deadline);
        prepared = true;
      }
      return;
    }
    script.check(body.at("phase") == "authorized" && !authorized);
    const bool matched = body.at("clientCertificateSha256") == host.registration->client;
    if (prepared) {
      pair();
      clients.front()["certificateSha256"] = body.at("clientCertificateSha256");
      script.check(lease->poll() == matched);
      if (matched) {
        authorized = true;
        return;
      }
      script.check(frozen && !lease->available());
    }
    const auto conflict = script.read("peer", "lab.pairingReport");
    script.check(!authorized && events.empty() && (!prepared || !matched));
    script.decide("conflict");
    script.response(conflict, 3001);
    script.decide("deny");
  }

  void DenbarDesktopReplay::media_event() {
    const auto &kind = script.row().at("frame").at("payload").at("kind");
    now = script.time(script.row().at("frame").at("ts"));
    script.check(authorized && !frozen && !revoked);
    if (kind == "CLIENT_CONNECTED") {
      script.check(script.row().at("requires") == "local_handshake" && events.empty());
      media_state.update({{"appId", "7608024"}, {"appOwner", context.session}, {"connected", true}, {"streams", 1}, {"frameSent", false}, {"runId", new_id()}, {"certificateSha256", host.registration->client}, {"inputsIdle", false}, {"idle", false}});
    } else if (kind == "FIRST_FRAME") {
      script.check(events.size() == 1 && events.front().at("payload").at("kind") == "CLIENT_CONNECTED");
      media_state["frameSent"] = true;
    } else {
      script.check(kind == "CLIENT_DISCONNECTED" && !events.empty());
      media_state["connected"] = false;
      media_state["streams"] = 0;
    }
    const auto before = events.size();
    script.check(lease->poll() && events.size() == before + 1);
    script.check(events.back().at("ts") == now);
    auto body = decode(outbound(events.back())).at("payload");
    script.check(body.at("reason") == (kind == "FIRST_FRAME" ? "complete_video_send" : "enet_control"));
    body.erase("reason");
    script.notification("event", body, kind == "CLIENT_CONNECTED" ? "playing" : kind == "FIRST_FRAME" ? "instance_only" :
                                                                                                        "grace");
  }

  void DenbarDesktopReplay::run() {
    register_host();
    while (!script.ended()) {
      const auto at = script.position;
      const auto name = script.type();
      if (name == "health") {
        health();
      } else if (name == "lab.hostEvidence") {
        evidence();
      } else if (name == "ping") {
        heartbeat();
      } else if (name == "cmd.prepare" || name == "cmd.recycle") {
        receive_command(name == "cmd.prepare");
      } else if (name == "lab.prepareContext") {
        query();
      } else if (name == "lab.pairingReport") {
        pairing();
      } else if (name == "cmd.result") {
        // A successful generic result cannot create a target without a durable opening receipt.
        const auto early = script.read("peer", name);
        script.check(pending && !posts && !prepared && early.at("payload").at("commandId") == command.at("payload").at("commandId") && early.at("payload").at("success") == true);
        pending = {};
        script.decide("no_target");
      } else if (name == "event") {
        media_event();
      } else if (name == "restore_eligibility") {
        script.check(!operator_enabled && !eligible && !posts && !prepares && !prepared && !queries && journal->checkpoint().is_null() && !journal->unfinished() && window.is_null() && events.empty());
        operator_enabled = true;
        script.local(name, "require_operator_and_new_evidence");
      } else if (name == "manual_cleanup_check") {
        script.check(terminal && revoked && recycled && closes == 1 && deletes == 1 && unpairs == 1 && !lease->available() && !recheck() && frozen && clients.empty() && window.is_null() && media_state.at("inputsIdle") == true && media_state.at("appId") == "0" && events.size() == 2u);
        const auto evidence = journal->checkpoint().at("lastMediaEvents");
        script.check(evidence.size() == 3 && evidence.at("CLIENT_DISCONNECTED").at("reason") == "withdrawal_verified");
        for (const auto &entry : evidence) {
          script.check(entry.at("sessionId") == context.session && entry.at("runId") == media_state.at("runId"));
        }
        script.local(name, "verify_closed_and_held");
      } else {
        script.check(false);
      }
      script.check(!script.error && script.position > at && posts <= 1 && prepares <= 1 && closes <= 1);
    }
    if (branch == "no-capability" || branch == "pending-save" || branch == "unmeasured") {
      // Their Windows projections end at registration. Probe the missing prerequisites locally as well.
      next();
      command["ts"] = now;
      if (branch == "no-capability") {
        lab.negotiated = false;
      } else if (branch == "pending-save") {
        command["payload"]["downloadUrl"] = "https://invalid.example/" + new_id();
      } else {
        host.registration.reset();
        context.terms = desktop_terms_t {new_id(), "LAB_1080P60", now + 90000, now + 120000};
      }
      const auto result = deliver(command);
      script.check(result.at("reason") == (branch == "no-capability" ? "capability_unavailable" : branch == "pending-save" ? "save_pending" :
                                                                                                                             "context_mismatch"));
      script.check(!posts && events.empty());
    } else if (branch == "window-expired") {
      now = journal->checkpoint().at("deadline");
      script.check(!lease->poll() && window.is_null() && frozen && !authorized);
    } else if (branch == "revoke-unknown") {
      script.check(unpairs == 2 && !revoked && !recycled && clients.size() == 1 && clients.front().at("uuid") == uuid);
    }
    script.check(!script.error);
  }

  /** @brief Read one private pipe in test order, assigning a different independent record to every test case. */
  TEST_P(DenbarDesktopReplay, MatchesInstanceProjection) {
    std::string line;
    ASSERT_TRUE(static_cast<bool>(std::getline(std::cin, line)));
    try {
      load(decode(line));
      run();
    } catch (...) {
      FAIL() << "Rejected step " << script.position + 1 << " at check " << script.error;
    }
    RecordProperty("ordinal", GetParam());
    RecordProperty("validated", static_cast<int>(script.position));
    RecordProperty("prepare", prepares);
    RecordProperty("windows", posts);
    RecordProperty("authorized", static_cast<int>(authorized));
    RecordProperty("revoked", static_cast<int>(revoked));
    RecordProperty("recycled", static_cast<int>(recycled));
    RecordProperty("terminal", static_cast<int>(terminal));
    RecordProperty("events", static_cast<int>(events.size()));
  }

  /** @brief Require an independently altered direction, receipt, binding, timing, outcome or order to fail. */
  TEST_P(DenbarDesktopReplay, RejectsAlteredProjection) {
    std::string line;
    ASSERT_TRUE(static_cast<bool>(std::getline(std::cin, line)));
    load(decode(line));
    EXPECT_THROW(run(), std::exception);
    ASSERT_NE(script.error, 0u);
    RecordProperty("rejected", 1);
  }

  GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DenbarDesktopReplay);
  INSTANTIATE_TEST_SUITE_P(Offline, DenbarDesktopReplay, ::testing::Range(0, std::getenv("DENBAR_R1_DESKTOP") ? 45 : std::getenv("DENBAR_R1_MUTANTS") ? 23 :
                                                                                                                                                        0));
}  // namespace
#endif

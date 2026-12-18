/**
 * @file tests/unit/test_denbar_instance.cpp
 * @brief Replay Java commands against an isolated durable instance and simulated local media.
 */
// test includes
#include "../tests_common.h"

#ifdef _WIN32
  // standard includes
  #include <cstdlib>
  #include <filesystem>
  #include <fstream>
  #include <iostream>
  #include <set>
  #include <utility>
  #include <vector>

  // lib includes
  #include <sqlite3.h>

  // local includes
  #include "src/crypto.h"
  #include "src/denbar/instance/command_journal.h"
  #include "src/denbar/instance/local_media_client.h"
  #include "src/denbar/instance/residue.h"
  #include "src/denbar/instance/simulator.h"
  #include "src/uuid.h"

namespace {
  using namespace denbar::instance;
  namespace fs = std::filesystem;

  /** @brief A test-owned instance state directory, unrelated to any media trust store. */
  class DenbarInstance: public BaseTest {
  protected:
    const fs::path root = fs::path(SUNSHINE_TEST_BIN_DIR) / ("instance-" + uuid_util::uuid_t::generate().string());  ///< Unique private test state.
    const fs::path database = root / "commands.db";  ///< Reopened between deliveries.
    const std::string key = crypto::rand(32);  ///< Ephemeral command authentication key.
    const std::string command = "01J00000000000000000000001";  ///< Synthetic command correlation.
    const std::string session = "01J00000000000000000000002";  ///< Synthetic session correlation.
    const std::string pin = "0" + crypto::rand_alphabet(3, "0123456789");  ///< Generated proof with a leading zero.
    json prepare = {{"v", 1}, {"type", "cmd.prepare"}, {"id", "01J00000000000000000000003"}, {"ts", 1000}, {"payload", {{"commandId", command}, {"sessionId", session}, {"gameId", "LAB_DESKTOP"}, {"pin", pin}}}};  ///< Simulated Java delivery.
    std::vector<std::string> calls;  ///< Record only the order of non-secret effects.

    /** @brief Provision a fresh journal exactly once. */
    void SetUp() override {
      BaseTest::SetUp();
      ASSERT_TRUE(fs::create_directory(root));
      command_journal_t create(database, key, true);
      EXPECT_TRUE(create.last_completed().empty());
    }

    /** @brief Remove the test-owned journal after its connections close. */
    void TearDown() override {
      fs::remove_all(root);
      BaseTest::TearDown();
    }

    /** @brief Simulate the gateway receipt and one irreversible media POST. */
    json deliver(command_journal_t &journal) {
      return journal.dispatch(prepare, [&](const json &ack) {
        EXPECT_EQ(ack, json({{"commandId", command}}));
        calls.emplace_back("ack");
      },
                              [&](bool replay) -> std::string {
                                calls.emplace_back(replay ? "lookup" : "open");
                                return replay ? "unknown" : "";
                              });
    }
  };

  /** @brief Delivery identity is independent of the durable business command. */
  TEST_F(DenbarInstance, ChangedEnvelopeAndProcessRestartOpenOnlyOnce) {
    const json expected {{"commandId", command}, {"success", true}};
    {
      command_journal_t journal(database, key);
      EXPECT_EQ(deliver(journal), expected);
      prepare["id"] = "01J00000000000000000000004";
      prepare["ts"] = 2000;
      EXPECT_EQ(deliver(journal), expected);
      EXPECT_THROW(command_journal_t(database, key), std::runtime_error);
    }
    command_journal_t restarted(database, key);
    EXPECT_EQ(restarted.last_completed(), command);
    EXPECT_EQ(deliver(restarted), expected);
    EXPECT_EQ(calls, (std::vector<std::string> {"ack", "open", "ack", "ack"}));
    prepare["payload"]["pin"] = "1" + pin.substr(1);
    EXPECT_EQ(deliver(restarted).at("reason"), "command_conflict");
    prepare["payload"]["sessionId"] = prepare.at("id");
    EXPECT_EQ(deliver(restarted).at("reason"), "command_conflict");
    EXPECT_EQ(calls.size(), 4u);
  }

  /** @brief A slow command must not delay durable receipts, lose its session or allow a second POST. */
  TEST_F(DenbarInstance, QueuedReceiptsRetainFirstOwnershipAndCompleteInOrder) {
    command_journal_t journal(database, key);
    const auto receive = [&](const json &frame) {
      return journal.accept(frame, [&](const json &) {
        calls.emplace_back("ack");
      },
                            [&](bool replay) -> std::string {
                              EXPECT_FALSE(replay);
                              calls.emplace_back("open");
                              return "";
                            });
    };
    const auto first = receive(prepare);
    prepare["id"] = new_id();
    const auto duplicate = receive(prepare);
    prepare["payload"]["pin"] = "1" + pin.substr(1);
    const auto conflict = receive(prepare);
    prepare["payload"]["commandId"] = new_id();
    const auto competing = receive(prepare);
    EXPECT_EQ(calls, (std::vector<std::string> {"ack", "ack", "ack"}));
    EXPECT_TRUE(journal.last_completed().empty());
    const auto saved = first();
    EXPECT_EQ(saved.at("success"), true);
    EXPECT_EQ(duplicate(), saved);
    EXPECT_EQ(conflict().at("reason"), "command_conflict");
    EXPECT_EQ(competing().at("reason"), "session_conflict");
    EXPECT_EQ(calls, (std::vector<std::string> {"ack", "ack", "ack", "open"}));
    EXPECT_EQ(journal.last_completed(), prepare.at("payload").at("commandId").get<std::string>());
  }

  /** @brief A lost response after a POST must enter reconciliation, even across restart. */
  TEST_F(DenbarInstance, UnfinishedCommandCannotReissuePostOrExposeSecrets) {
    const auto url = "https://invalid.example/" + uuid_util::uuid_t::generate().string();
    prepare["payload"]["downloadUrl"] = url;
    {
      command_journal_t journal(database, key);
      EXPECT_THROW(journal.dispatch(prepare, [&](const json &) {
        calls.emplace_back("ack");
      },
                                    [&](bool replay) -> std::string {
                                      EXPECT_FALSE(replay);
                                      calls.emplace_back("open");
                                      throw std::runtime_error("fixture lost response");
                                    }),
                   std::runtime_error);
      EXPECT_TRUE(journal.last_completed().empty());
    }
    std::ifstream input(database, std::ios::binary);
    const std::string bytes {std::istreambuf_iterator<char>(input), {}};
    EXPECT_TRUE(bytes.find(url) == std::string::npos);
    EXPECT_TRUE(bytes.find("\"pin\"") == std::string::npos);
    command_journal_t restarted(database, key);
    EXPECT_EQ(deliver(restarted).at("reason"), "unknown");
    EXPECT_EQ(calls, (std::vector<std::string> {"ack", "open", "ack", "lookup"}));
    EXPECT_EQ(deliver(restarted).at("reason"), "unknown");
    EXPECT_EQ(calls.back(), "ack");
  }

  /** @brief A second business command cannot revive a previous session. */
  TEST_F(DenbarInstance, DifferentPrepareForSameSessionIsRejectedAfterReceipt) {
    command_journal_t owner(database, key);
    EXPECT_EQ(deliver(owner).at("success"), true);
    prepare["payload"]["commandId"] = new_id();
    const auto duplicate = owner.dispatch(prepare, [&](const json &) {
      calls.emplace_back("ack");
    },
                                          [](bool) -> std::string {
                                            ADD_FAILURE() << "A different command must not open the same session twice";
                                            return "";
                                          });
    EXPECT_EQ(duplicate.at("reason"), "session_conflict");
    EXPECT_EQ(calls, (std::vector<std::string> {"ack", "open", "ack"}));
  }

  /** @brief Reject ambiguous wire data before it reaches the command journal. */
  TEST_F(DenbarInstance, ValidatesPublishedV1AndDropsUnrecognizedOptionalFields) {
    auto extra = prepare;
    extra["payload"]["extension"] = true;
    extra["payload"]["downloadUrl"] = nullptr;
    EXPECT_TRUE(inbound(extra.dump()) == prepare);
    EXPECT_THROW(decode(R"({"payload":{"k":1,"k":2}})"), std::invalid_argument);
    EXPECT_THROW(decode(std::string(65537, ' ')), std::invalid_argument);
    EXPECT_THROW(decode(std::string(66, '[') + std::string(66, ']')), std::invalid_argument);
    for (const auto &field : {"id", "type", "v", "ts", "payload"}) {
      auto invalid = prepare;
      invalid.erase(field);
      EXPECT_THROW(inbound(invalid.dump()), std::exception);
    }
    for (const auto &field : {"pin", "sessionId", "commandId", "gameId"}) {
      auto invalid = prepare;
      invalid["payload"].erase(field);
      EXPECT_THROW(inbound(invalid.dump()), std::exception);
    }
    for (const auto &mutation : {json {{"v", 1.0}}, json {{"v", 2}}, json {{"id", "incorrect"}}, json {{"ts", -1}}, json {{"ts", UINT64_MAX}}, json {{"type", "lab.prepareContext"}}, json {{"re", command}}}) {
      auto invalid = prepare;
      invalid.update(mutation);
      EXPECT_THROW(inbound(invalid.dump()), std::exception);
    }
    EXPECT_FALSE(ulid("81J00000000000000000000002"));
    EXPECT_FALSE(ulid("01J0000000000000000000000I"));
    EXPECT_TRUE(ulid(new_id()));
    prepare["payload"]["pin"] = 42;
    EXPECT_THROW(inbound(prepare.dump()), std::exception);
  }

  /** @brief Preserve known save attributes for conflict detection, never dereference an upload or download. */
  TEST_F(DenbarInstance, ValidatesSaveReferencesAndUnsupportedOperations) {
    const auto url = "https://invalid.example/" + new_id();
    prepare["payload"]["downloadUrl"] = url;
    prepare["payload"]["incrementalDownloadUrls"] = json::array({url});
    EXPECT_TRUE(inbound(prepare.dump()) == prepare);
    prepare["payload"]["incrementalDownloadUrls"] = json::array({"file:///invalid"});
    EXPECT_THROW(inbound(prepare.dump()), std::invalid_argument);
    json payload {{"commandId", command}, {"sessionId", session}, {"uploadId", new_id()}, {"expiresAt", 1000}};
    EXPECT_THROW(inbound(envelope("cmd.recycle", payload).dump()), std::invalid_argument);
    payload["uploadUrl"] = url;
    EXPECT_TRUE(inbound(envelope("cmd.recycle", payload).dump()).at("payload") == payload);
    for (const auto type : {"cmd.reboot", "cmd.restore", "cmd.content", "cmd.maintain"}) {
      const auto frame = envelope(type, {{"commandId", command}, {"enabled", false}, {"taskId", "task"}});
      EXPECT_EQ(inbound(frame.dump()).at("type"), type);
    }
  }

  /** @brief Exercise each independently approved Java example without treating it as a command to execute. */
  TEST(DenbarInstanceProtocol, PublishedInstanceAccessR1) {
    if (!std::getenv("DENBAR_R1_CODEC")) {
      GTEST_SKIP() << "Run tests/denbar/instance_contract.py with the approved offline package";
    }
    std::set<std::string> types;
    unsigned incoming = 0;
    unsigned outgoing = 0;
    unsigned rejected = 0;
    std::string line;
    while (std::getline(std::cin, line)) {
      try {
        const auto frame = decode(line);
        const auto type = frame.at("type").get<std::string>();
        types.insert(type);
        if (type == "cmd.ack" || type == "cmd.result" || (!type.starts_with("cmd.") && !type.ends_with(".result"))) {
          ASSERT_TRUE(decode(outbound(frame)) == frame);
          ++outgoing;
        } else {
          const auto message = inbound(line);
          ASSERT_TRUE(message == frame);
          if (type == "cmd.prepare") {
            ASSERT_TRUE(message.at("payload").at("pin").get<std::string>().starts_with("0"));
          }
          if (message.contains("code") && message.at("code") != 0) {
            ASSERT_TRUE(message.at("payload").is_null());
            ++rejected;
          }
          ++incoming;
        }
      } catch (...) {
        FAIL() << "Codec rejected a published example at ordinal " << incoming + outgoing + 1;
      }
    }
    EXPECT_EQ(types.size(), 18u);
    EXPECT_EQ(incoming, 14u);
    EXPECT_EQ(outgoing, 8u);
    EXPECT_EQ(rejected, 4u);
    RecordProperty("validated", incoming + outgoing);
  }

  /** @brief Accept save replies for field compatibility without opening storage or requesting a transfer. */
  TEST_F(DenbarInstance, SaveRepliesAreResponsesOnly) {
    for (const auto kind : {"save.url.result", "save.complete.result"}) {
      auto response = envelope(kind, json::object());
      response.update({{"code", 0}, {"re", new_id()}, {"msg", ""}});
      if (response.at("type") == "save.url.result") {
        EXPECT_THROW(inbound(response.dump()), std::exception);
        response["payload"] = {{"expiresAt", 5000}, {"uploadUrl", "https://invalid.example/" + new_id()}};
        EXPECT_TRUE(inbound(response.dump()) == response);
        response["payload"]["uploadId"] = "bad";
        EXPECT_THROW(inbound(response.dump()), std::exception);
        response["payload"]["uploadId"] = nullptr;
      }
      EXPECT_TRUE(inbound(response.dump()) == response);
      response["code"] = 1001;
      EXPECT_THROW(inbound(response.dump()), std::exception);
      response["payload"] = nullptr;
      EXPECT_TRUE(inbound(response.dump()) == response);
      response["re"] = response.at("id");
      EXPECT_THROW(inbound(response.dump()), std::exception);
    }
  }

  /** @brief Ensure no command, experimental action or invalid event can leave through v1. */
  TEST_F(DenbarInstance, EncodesOnlyRegisteredPeerActions) {
    EXPECT_THROW(outbound(prepare), std::exception);
    EXPECT_THROW(outbound(envelope("lab.pairingReport", json::object())), std::exception);
    auto ack = envelope("cmd.ack", {{"commandId", command}});
    EXPECT_TRUE(decode(outbound(ack)) == ack);
    ack["re"] = new_id();
    EXPECT_THROW(outbound(ack), std::exception);
    for (const auto kind : {"CLIENT_CONNECTED", "CLIENT_DISCONNECTED", "FIRST_FRAME", "GAME_EXITED", "SELF_CHECK_PASSED", "SELF_CHECK_FAILED"}) {
      auto event = envelope("event", {{"kind", kind}, {"sessionId", nullptr}, {"reason", nullptr}});
      if (!std::string_view(kind).starts_with("SELF_CHECK_")) {
        EXPECT_THROW(outbound(event), std::exception);
        event["payload"]["sessionId"] = session;
      }
      EXPECT_TRUE(decode(outbound(event)) == event);
      event["payload"]["sessionId"] = "wrong";
      EXPECT_THROW(outbound(event), std::exception);
    }
    auto save = envelope("save.complete", {{"sessionId", session}, {"uploadId", command}, {"sizeBytes", 1}, {"sha256", std::string(64, 'a')}});
    EXPECT_TRUE(decode(outbound(save)) == save);
    save["payload"]["sizeBytes"] = 0;
    EXPECT_THROW(outbound(save), std::exception);
    save["payload"]["sizeBytes"] = 1;
    save["payload"]["sha256"] = std::string(64, 'A');
    EXPECT_THROW(outbound(save), std::exception);
    auto health = envelope("health", {{"sunshineRunning", true}, {"clientConnected", false}, {"gameProcess", nullptr}, {"gpuTemperatureC", 52}, {"gpuUtilizationPercent", 50}});
    EXPECT_TRUE(decode(outbound(health)) == health);
    for (const auto value : {-1, 101}) {
      health["payload"]["gpuUtilizationPercent"] = value;
      EXPECT_THROW(outbound(health), std::exception);
    }
    auto hello = envelope("hello", {{"assetId", "host"}, {"games", json::array()}, {"instanceVersion", "test"}, {"gpuModel", "synthetic"}, {"privateIp", "198.18.0.1"}, {"lastCompletedCommandId", nullptr}});
    EXPECT_TRUE(decode(outbound(hello)) == hello);
    hello["payload"]["games"].push_back({{"gameId", "game"}, {"version", " "}});
    EXPECT_THROW(outbound(hello), std::exception);
    EXPECT_THROW(outbound(envelope("cmd.result", {{"commandId", command}, {"success", true}, {"reason", std::string(65536, 'a')}})), std::exception);
  }

  /** @brief Reject alternative paths, credentials, redirects and endpoints for other roles. */
  TEST(DenbarInstanceProtocol, PreflightUsesOnlyTheInstanceEndpoint) {
    const auto parse = [](const std::string &url) {
      return gateway({{"gateway", {{"instanceUrl", url}, {"boxUrl", "ignored"}}}});
    };
    EXPECT_EQ(parse("wss://127.0.0.1:8443/ws/instance").second, "8443");
    EXPECT_EQ(parse("wss://gateway.example/ws/instance").second, "443");
    for (const auto url : {"ws://host/ws/instance", "wss://host/ws", "wss://x@host/ws/instance", "wss://host:65536/ws/instance", "wss://host/ws/instance?x", "wss://host/other/ws/instance", "wss:///ws/instance"}) {
      EXPECT_THROW(parse(url), std::invalid_argument);
    }
    for (const auto value : {"127.1", "01.1.1.1", "192.0.2.256", "224.0.0.1", "0.0.0.0", "::1", "host", "10.0.0.1/24"}) {
      EXPECT_FALSE(unicast(value));
    }
    EXPECT_TRUE(unicast("192.0.2.10"));
    EXPECT_EQ(denbar::instance::fingerprint(std::string(64, 'a')), std::string(64, 'A'));
    EXPECT_TRUE(denbar::instance::fingerprint(std::string(64, 'x')).empty());
  }

  /** @brief A simulated enrollment cannot adopt another identity or an interrupted command after a restart. */
  TEST_F(DenbarInstance, SimulatorIsolatesUnfinishedReceipts) {
    const json owner {{"assetId", "synthetic"}};
    prepare["payload"]["gameId"] = "simulator-game";
    {
      command_journal_t journal(database, key);
      EXPECT_THROW(simulator_t(journal, owner), std::exception);
      simulator_t::enroll(journal, owner);
      EXPECT_THROW(simulator_t::enroll(journal, owner), std::exception);
      EXPECT_THROW(simulator_t(journal, json::object()), std::exception);
      EXPECT_FALSE(journal.unfinished());
      journal.accept(prepare, [&](const json &) {
        EXPECT_TRUE(journal.unfinished());
      },
                     [](bool) {
                       return "";
                     });
    }
    command_journal_t journal(database, key);
    simulator_t instance(journal, owner);
    EXPECT_FALSE(instance.ready());
    const auto result = journal.dispatch(prepare, [](const auto &) {
    },
                                         [&](bool reconcile) {
                                           EXPECT_TRUE(reconcile);
                                           return instance.execute(prepare, reconcile, [] {
                                             return true;
                                           });
                                         });
    EXPECT_EQ(result.at("reason"), "reconciliation_required");
    EXPECT_EQ(journal.checkpoint().at("prepareCount"), 0);
    EXPECT_FALSE(journal.unfinished());
    EXPECT_FALSE(simulator_t(journal, owner).ready());
  }

  /** @brief Neither a lost socket nor dropping a queued result may undo a conflict isolation. */
  TEST_F(DenbarInstance, ConflictIsDurableBeforeTheWorkerOrSocketCanDisappear) {
    command_journal_t journal(database, key);
    const json owner {{"assetId", "synthetic"}};
    simulator_t::enroll(journal, owner);
    simulator_t policy(journal, owner, [] {
      return 1001;
    });
    prepare["payload"]["gameId"] = "simulator-game";
    EXPECT_EQ(policy.execute(prepare, false, [] {
      return false;
    }),
              "self_check_failed");
    int fences = 0;
    const auto enqueue = [&](const json &frame) {
      return journal.accept(frame, [](const json &) {
      },
                            [&](bool retry) {
                              return policy.execute(prepare, retry, [] {
                                return true;
                              });
                            },
                            [&] {
                              ++fences;
                              policy.quarantine();
                            });
    };
    const auto running = enqueue(prepare);
    auto altered = prepare;
    altered["payload"]["sessionId"] = new_id();
    enqueue(altered);
    EXPECT_EQ(fences, 1);
    EXPECT_FALSE(policy.ready());
    EXPECT_EQ(journal.checkpoint().at("phase"), "quarantined");
    EXPECT_EQ(running().at("reason"), "reconciliation_required");
    altered = prepare;
    altered["payload"]["commandId"] = new_id();
    const auto second = enqueue(altered);
    EXPECT_EQ(fences, 2);
    EXPECT_EQ(second().at("reason"), "session_conflict");
    EXPECT_EQ(journal.checkpoint().at("prepareCount"), 0);
  }

  /** @brief Enforce the original issue time, including time spent waiting in the work queue. */
  TEST_F(DenbarInstance, SimulatorEnforcesResultBudgetsAndOrder) {
    command_journal_t journal(database, key);
    const json owner {{"assetId", "synthetic"}};
    simulator_t::enroll(journal, owner);
    std::int64_t now = 1000;
    simulator_t instance(journal, owner, [&] {
      return now;
    });
    auto request = prepare;
    const auto submit = [&] {
      return instance.execute(request, false, [] {
        return true;
      });
    };
    EXPECT_EQ(submit(), "game_unavailable");
    request["type"] = "cmd.reboot";
    EXPECT_EQ(submit(), "unsupported_command");
    request["type"] = "cmd.restore";
    EXPECT_EQ(submit(), "invalid_phase");
    request["type"] = "cmd.recycle";
    EXPECT_EQ(submit(), "invalid_phase");
    request["type"] = "cmd.prepare";
    request["payload"]["gameId"] = "simulator-game";
    now += 89999;
    EXPECT_TRUE(submit().empty());
    EXPECT_EQ(submit(), "invalid_phase");
    request["type"] = "cmd.recycle";
    request["payload"]["sessionId"] = new_id();
    EXPECT_EQ(submit(), "invalid_phase");
    request["payload"]["sessionId"] = session;
    now = 600999;
    EXPECT_TRUE(submit().empty());
    request["type"] = "cmd.restore";
    now++;
    EXPECT_EQ(submit(), "command_expired");
    EXPECT_FALSE(instance.ready());
    EXPECT_EQ(journal.checkpoint().at("imageGeneration"), 0);
  }

  /** @brief An overdue or unconfirmed simulated effect cannot produce a successful completion. */
  TEST_F(DenbarInstance, SimulatorRejectsLateEffectsAndFailedRecheck) {
    command_journal_t journal(database, key);
    prepare["payload"]["gameId"] = "simulator-game";
    const json owner {{"assetId", "synthetic"}};
    for (const auto kind : {"cmd.prepare", "cmd.recycle", "cmd.restore"}) {
      for (const auto late : {true, false}) {
        journal.checkpoint(nullptr);
        simulator_t::enroll(journal, owner);
        std::int64_t now = 1000;
        simulator_t instance(journal, owner, [&] {
          return now;
        });
        auto request = prepare;
        for (const auto phase : {"cmd.prepare", "cmd.recycle", "cmd.restore"}) {
          request["type"] = phase;
          if (std::string_view(phase) == kind) {
            bool checked = false;
            const auto reason = instance.execute(request, false, [&] {
              if (std::exchange(checked, true)) {
                now += request.at("type") == "cmd.prepare" ? 90000 : 600000;
                return late;
              }
              return true;
            });
            EXPECT_EQ(reason, late ? "command_expired" : "self_check_failed");
            EXPECT_FALSE(instance.ready());
            break;
          }
          EXPECT_TRUE(instance.execute(request, false, [] {
                                return true;
                              })
                        .empty());
        }
      }
    }
  }

  /** @brief Retries must retain the original envelope, timestamp, inventory and request ID. */
  TEST_F(DenbarInstance, RetryHelloWithoutChangingTheRequest) {
    channel_t channel;
    const auto original = channel.hello(json::object(), command);
    EXPECT_TRUE(channel.tick(1999, nullptr).empty());
    EXPECT_EQ(channel.tick(2000, nullptr), std::vector<json> {original});
    EXPECT_TRUE(channel.tick(2001, nullptr).empty());
    EXPECT_EQ(channel.tick(4000, nullptr), std::vector<json> {original});
    EXPECT_THROW(channel.tick(5000, nullptr), std::invalid_argument);
  }

  /** @brief Late acknowledgements do not advance a fresh connection or clear a pending heartbeat. */
  TEST_F(DenbarInstance, WaitsForHelloAndKeepsPingingWithoutHealth) {
    channel_t channel;
    const auto greeting = channel.hello(json::object(), command);
    EXPECT_EQ(greeting.at("payload").at("lastCompletedCommandId"), command);
    auto reply = envelope("hello.result", json::object());
    reply.update({{"code", 0}, {"msg", ""}, {"re", new_id()}});
    channel.reply(inbound(reply.dump()));
    EXPECT_TRUE(channel.tick(100, nullptr).empty());
    EXPECT_THROW(channel.tick(5000, nullptr), std::invalid_argument);
    reply["re"] = greeting.at("id");
    channel.reply(reply);
    EXPECT_TRUE(channel.ready());
    json health {{"sunshineRunning", true}};
    const auto first = channel.tick(0, health);
    ASSERT_EQ(first.size(), 2u);
    reply["type"] = "ping.result";
    reply["re"] = first.front().at("id");
    channel.reply(reply);
    reply["code"] = 1001;
    reply["payload"] = nullptr;
    EXPECT_NO_THROW(channel.reply(inbound(reply.dump())));
    EXPECT_TRUE(channel.tick(999, health).empty());
    EXPECT_EQ(channel.tick(1000, health).size(), 1u);
    EXPECT_EQ(channel.tick(5000, health).size(), 2u);
    health["sunshineRunning"] = false;
    EXPECT_EQ(channel.tick(5050, health).at(0).at("type"), "health");
    for (int i = 6; i < 64; ++i) {
      const auto frames = channel.tick(i * 1000, nullptr);
      ASSERT_EQ(frames.size(), 1u);
      EXPECT_EQ(frames.at(0).at("type"), "ping");
    }
    EXPECT_THROW(channel.tick(64000, nullptr), std::invalid_argument);
  }

  /** @brief Never silently recreate an erased, corrupt or differently provisioned journal. */
  TEST_F(DenbarInstance, MissingOrMismatchedStateRejectsBeforeReceipt) {
    EXPECT_THROW(command_journal_t(database, crypto::rand(32)), std::runtime_error);
    EXPECT_THROW(command_journal_t(database, key, true), std::runtime_error);
    EXPECT_THROW(command_journal_t(root / "absent", key), std::runtime_error);
    std::ofstream(database, std::ios::trunc) << "corrupt";
    EXPECT_THROW(command_journal_t(database, key), std::runtime_error);
    EXPECT_TRUE(calls.empty());
  }

  /** @brief Preserve unknown files and refuse empty, missing, nonlocal or ambiguous scratch policy. */
  TEST_F(DenbarInstance, ResidueChecksNeverDeleteOrTraverseUntrustedLocations) {
    const auto one = root / "one";
    const auto two = root / "two";
    const auto utf8 = [](const fs::path &path) {
      const auto bytes = fs::absolute(path).u8string();
      return std::string(bytes.begin(), bytes.end());
    };
    const auto directories = json::array({utf8(one), utf8(two)});
    EXPECT_FALSE(residue_free(nullptr));
    EXPECT_FALSE(residue_free(json::array()));
    EXPECT_FALSE(residue_free(directories));
    ASSERT_TRUE(fs::create_directory(one));
    ASSERT_TRUE(fs::create_directory(two));
    EXPECT_TRUE(residue_free(directories));
    EXPECT_FALSE(residue_free(json::array({utf8(one), utf8(one)})));
    EXPECT_FALSE(residue_free(json::array({utf8(one), 1})));
    EXPECT_FALSE(residue_free(json::array({"relative"})));
    EXPECT_FALSE(residue_free(json::array({"//server/share"})));
    EXPECT_FALSE(residue_free(json::array({utf8(one / ".." / "two")})));
    EXPECT_FALSE(residue_free(json::array({utf8(one) + "."})));
    EXPECT_FALSE(residue_free(json::array({utf8(one) + '\0' + "ignored"})));
    std::ofstream(two / "preserve.bin") << "unknown";
    EXPECT_FALSE(residue_free(directories));
    EXPECT_FALSE(residue_free(json::array({utf8(two / "preserve.bin")})));
    EXPECT_EQ(fs::file_size(two / "preserve.bin"), 7u);
  }

  /** @brief Reject incomplete pinned identities before any socket can be created. */
  TEST_F(DenbarInstance, InvalidManagementIdentitiesDoNotCreateRequests) {
    const auto leaf = std::string(64, 'A');
    EXPECT_THROW(loopback("invalid", "fixture", key), std::invalid_argument);
    EXPECT_THROW(loopback(leaf, "", key), std::invalid_argument);
    EXPECT_THROW(loopback(leaf, "fixture:user", key), std::invalid_argument);
    EXPECT_THROW(loopback(leaf, "fixture", ""), std::invalid_argument);
    EXPECT_TRUE(loopback(leaf, "fixture", key));
  }

  /** @brief Invalid IDs, roles, CSRF and TTL values must never reach a mutation. */
  TEST_F(DenbarInstance, ManagementBodiesRejectInvalidFieldsAndUnknownSnapshots) {
    std::string token = "synthetic";
    local_media_client_t media([&](const auto &method, const auto &path, const json &, const auto &) {
      calls.emplace_back(method);
      EXPECT_EQ(method, "GET");
      if (path == "/api/csrf-token") {
        return reply_t {200, {{"csrf_token", token}}};
      }
      return reply_t {200, {{"status", false}, {"named_certs", json::array()}}};
    });
    const auto open = [&](const std::string &address, const std::string &code, const std::string &role, int ttl) {
      return media.open(session, address, code, role, [=] {
        return ttl;
      });
    };
    EXPECT_THROW(media.window(session + "&extra=1"), std::invalid_argument);
    EXPECT_THROW(media.close(""), std::invalid_argument);
    EXPECT_THROW(media.unpair(""), std::invalid_argument);
    EXPECT_THROW(open("0.0.0.0", pin, "game", 2), std::invalid_argument);
    EXPECT_THROW(open("192.0.2.2", pin.substr(1), "desktop", 2), std::invalid_argument);
    EXPECT_THROW(open("192.0.2.2", pin, "", 2), std::invalid_argument);
    EXPECT_TRUE(calls.empty());
    EXPECT_THROW(open("192.0.2.2", pin, "game", 121), std::invalid_argument);
    EXPECT_THROW(open("192.0.2.2", pin, "desktop", 0), std::invalid_argument);
    token.push_back('\n');
    EXPECT_THROW(media.close(session), std::runtime_error);
    token = std::string("a\0b", 3);
    EXPECT_THROW(media.close_app(), std::runtime_error);
    EXPECT_THROW(media.observe(), std::runtime_error);
    EXPECT_THROW(media.clients(), std::runtime_error);
    EXPECT_EQ(calls.size(), 6u);
  }

  /** @brief Both presence of a usable command and a committed single-row update are necessary. */
  TEST_F(DenbarInstance, CannotReportSuccessForIgnoredJournalUpdates) {
    sqlite3 *db {};
    const auto path = database.u8string();
    ASSERT_EQ(sqlite3_open_v2(reinterpret_cast<const char *>(path.c_str()), &db, SQLITE_OPEN_READWRITE, nullptr), SQLITE_OK);
    const auto code = sqlite3_exec(db,
                                   "CREATE TRIGGER a BEFORE UPDATE ON host BEGIN SELECT RAISE(IGNORE); END;"
                                   "CREATE TRIGGER b BEFORE UPDATE ON commands BEGIN SELECT RAISE(IGNORE); END;",
                                   nullptr,
                                   nullptr,
                                   nullptr);
    ASSERT_EQ(sqlite3_close(db), SQLITE_OK);
    ASSERT_EQ(code, SQLITE_OK);
    command_journal_t journal(database, key);
    EXPECT_THROW(journal.checkpoint(json::object()), std::runtime_error);
    EXPECT_THROW(deliver(journal), std::runtime_error);
    EXPECT_TRUE(journal.last_completed().empty());
    EXPECT_THROW(deliver(journal), std::runtime_error);
    EXPECT_EQ(calls, (std::vector<std::string> {"ack", "open", "ack", "lookup"}));
  }
}  // namespace
#endif

/**
 * @file tests/unit/test_denbar_https.cpp
 * @brief Verify TLS request identity and actual GameStream admission with interleaved clients.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>

// lib includes
#include <boost/asio/ssl/host_name_verification.hpp>
#include <openssl/ssl.h>

// local includes
#include "src/config.h"
#include "src/crypto.h"
#include "src/denbar/host.h"
#include "src/denbar/session_policy.h"
#include "src/nvhttp.h"
#include "src/process.h"

/** @brief Isolated real TLS listener with generated, paired client certificates. */
class DenbarHttps: public BaseTest {
protected:
  std::filesystem::path directory;  ///< Private test credentials beneath the test build directory.
  std::string old_state;  ///< Restore production configuration after tests.
  std::unique_ptr<SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>> server;  ///< Actual production TLS implementation.
  std::shared_ptr<SimpleWeb::ScopeRunner> scope;  ///< Production handler lifetime guard.
  std::jthread worker;  ///< Isolated listener thread.
  unsigned short port {};  ///< Ephemeral loopback port.
  std::vector<std::string> clients;  ///< Paired UUIDs for explicit revocation tests.

  /** @brief Create credentials and bind only loopback with an ephemeral port. */
  void SetUp() override {
    BaseTest::SetUp();
    directory = std::filesystem::path(SUNSHINE_TEST_BIN_DIR) / "denbar-https";
    std::filesystem::create_directories(directory);
    old_state = config::nvhttp.file_state;
    config::nvhttp.file_state = (directory / "state.json").string();
    nvhttp::test_support::reset_client_state();
    const auto credentials = crypto::gen_creds("localhost", 2048);
    std::ofstream(directory / "cert.pem") << credentials.x509;
    std::ofstream(directory / "key.pem") << credentials.pkey;
    server = nvhttp::test_support::make_https_server((directory / "cert.pem").string(), (directory / "key.pem").string(), scope, true);
    server->config.address = "127.0.0.1";
    server->config.port = 0;
    std::promise<unsigned short> listening;
    auto ready = listening.get_future();
    worker = std::jthread([&] {
      server->start([&](unsigned short assigned) {
        listening.set_value(assigned);
      });
    });
    port = ready.get();
    ASSERT_NE(port, 0);
  }

  /** @brief Close listener and remove only fixture-owned test credentials. */
  void TearDown() override {
    server->stop();
    worker.join();
    server.reset();
    nvhttp::test_support::reset_client_state();
    config::nvhttp.file_state = old_state;
    std::filesystem::remove_all(directory);
    BaseTest::TearDown();
  }

  /** @brief Own a client connection whose handshake and HTTP send can be independently scheduled. */
  struct client_t {
    boost::asio::io_context io;  ///< Client's independent networking context.
    boost::asio::ssl::context context {boost::asio::ssl::context::tls_client};  ///< Generated client credentials.
    std::unique_ptr<boost::asio::ssl::stream<boost::asio::ip::tcp::socket>> socket;  ///< Handshaken connection.
  };

  /**
   * @brief Open a fresh TLS socket without registering or replacing the client identity.
   * @param client Fixture credentials and exact listener trust anchor.
   */
  void handshake(client_t &client) {
    client.socket = std::make_unique<boost::asio::ssl::stream<boost::asio::ip::tcp::socket>>(client.io, client.context);
    client.socket->lowest_layer().connect({boost::asio::ip::address_v4::loopback(), port});
    client.socket->handshake(boost::asio::ssl::stream_base::client);
  }

  /**
   * @brief Pair a client and finish TLS without sending HTTP yet.
   * @param name Identity expected in the route response.
   * @return Client whose HTTP request can be sent after another client's handshake.
   */
  std::unique_ptr<client_t> connect(const std::string &name) {
    const auto credentials = crypto::gen_creds(name, 2048);
    clients.push_back(nvhttp::test_support::add_client(name, credentials.x509, true));
    auto client = std::make_unique<client_t>();
    client->context.load_verify_file((directory / "cert.pem").string());
    client->context.set_verify_mode(boost::asio::ssl::verify_peer);
    client->context.set_verify_callback(boost::asio::ssl::host_name_verification("localhost"));
    client->context.use_certificate_chain(boost::asio::buffer(credentials.x509));
    client->context.use_private_key(boost::asio::buffer(credentials.pkey), boost::asio::ssl::context::pem);
    handshake(*client);
    return client;
  }

  /**
   * @brief Send one real HTTPS request on an already handshaken connection.
   * @param client TLS connection.
   * @param path Real route and query string.
   * @return Complete HTTP response including status and body.
   */
  std::string request(client_t &client, const std::string &path = "/identity") {
    const auto wire = "GET " + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    boost::asio::write(*client.socket, boost::asio::buffer(wire));
    std::string response;
    boost::system::error_code error;
    boost::asio::read(*client.socket, boost::asio::dynamic_buffer(response), error);
    // Finish close_notify before sending another request to this single-threaded listener.
    client.socket->shutdown(error);
    client.socket->lowest_layer().close(error);
    return response;
  }
};

/** @brief Each interleaved TLS request resolves its own paired client. */
TEST_F(DenbarHttps, InterleavedHandshakesRetainTheirOwnTrustedClientIdentity) {
  auto a = connect("client-a");
  auto b = connect("client-b");
  EXPECT_TRUE(request(*a).ends_with("client-a"));
  EXPECT_TRUE(request(*b).ends_with("client-b"));
}

/** @brief Reconnect with the original client certificate and a fresh TLS socket after targeted withdrawal. */
TEST_F(DenbarHttps, OriginalCertificateCannotReenterAfterTargetedWithdrawal) {
  auto previous = connect("previous-client");
  EXPECT_NE(SSL_get_verify_mode(previous->socket->native_handle()) & SSL_VERIFY_PEER, 0);
  EXPECT_TRUE(request(*previous).ends_with("previous-client"));
  const auto original = clients.back();
  auto current = connect("other-client");
  ASSERT_TRUE(nvhttp::unpair_client(original));
  EXPECT_TRUE(request(*current).ends_with("other-client"));
  handshake(*previous);
  EXPECT_TRUE(request(*previous).starts_with("HTTP/1.1 401"));
  EXPECT_FALSE(nvhttp::unpair_client(original));
}

/** @brief A new connection after withdrawal must bind each denial to its own GET path, without its query. */
TEST_F(DenbarHttps, RevokedClientReceivesPathSpecificGameStreamDenials) {
  auto client = connect("former-desktop");
  ASSERT_TRUE(request(*client).ends_with("former-desktop"));
  ASSERT_TRUE(nvhttp::unpair_client(clients.back()));
  for (const auto *path : {"/serverinfo", "/applist"}) {
    handshake(*client);
    const auto reply = request(*client, std::string(path) + "?uniqueid=synthetic&uuid=never-reflect-this");
    EXPECT_TRUE(reply.starts_with("HTTP/1.1 200"));
    EXPECT_NE(reply.find("status_code=\"401\""), std::string::npos);
    EXPECT_NE(reply.find(std::string("query=\"") + path + "\""), std::string::npos);
    EXPECT_NE(reply.find("The client is not authorized. Certificate verification failed."), std::string::npos);
    EXPECT_EQ(reply.find("never-reflect-this"), std::string::npos);
  }
  handshake(*client);
  EXPECT_TRUE(request(*client, "/applist-other").starts_with("HTTP/1.1 401"));
  auto next = connect("another-client");
  EXPECT_TRUE(request(*next).ends_with("another-client"));
}

/** @brief Recheck current authorization after the handshake and before routing. */
TEST_F(DenbarHttps, DisableOrUnpairAfterHandshakeRejectsTheDelayedRequest) {
  auto disabled = connect("disabled");
  ASSERT_TRUE(nvhttp::set_client_enabled(clients.back(), false));
  EXPECT_TRUE(request(*disabled).starts_with("HTTP/1.1 401"));
  auto removed = connect("removed");
  ASSERT_TRUE(nvhttp::unpair_client(clients.back()));
  EXPECT_TRUE(request(*removed).starts_with("HTTP/1.1 401"));
  auto next = connect("next");
  EXPECT_TRUE(request(*next).ends_with("next"));
}

/** @brief A request delayed until after revocation cannot use a previous TLS handshake to resume. */
TEST_F(DenbarHttps, RevokedHandshakeCannotResumeWhileAnotherClientIsAdmitted) {
  auto old = connect("previous-lease");
  const auto uuid = clients.back();
  // Finish both handshakes before revocation. The single listener waits for close_notify on a rejected TLS connection.
  auto current = connect("current-lease");
  ASSERT_TRUE(nvhttp::unpair_client(uuid));
  EXPECT_NE(request(*old, "/resume?rikey=00000000000000000000000000000000&rikeyid=1").find("status_code=\"401\""), std::string::npos);
  EXPECT_FALSE(nvhttp::unpair_client(uuid));
  EXPECT_TRUE(request(*current).ends_with("current-lease"));
}

/** @brief Revoking a handshaken client also blocks a delayed launch, without consuming the next lease. */
TEST_F(DenbarHttps, RevokedHandshakeCannotLaunchDesktopUnderTheNextIdentity) {
  auto old = connect("previous-desktop");
  const auto uuid = clients.back();
  auto current = connect("next-desktop");
  ASSERT_TRUE(nvhttp::unpair_client(uuid));
  const auto target = "/launch?appid=7608024&corever=1&localAudioPlayMode=0&rikey=" + util::hex_vec(crypto::rand(16), true) + "&rikeyid=1";
  EXPECT_NE(request(*old, target).find("status_code=\"401\""), std::string::npos);
  EXPECT_EQ(denbar::session_gate().state(), denbar::admission_state_e::idle);
  EXPECT_TRUE(request(*current).ends_with("next-desktop"));
}

/** @brief Configuration changes exclude concurrent launch and cancellation requests. */
TEST_F(DenbarHttps, RealLaunchAndCancelRespectTheSharedConfigurationGate) {
  auto &gate = denbar::session_gate();
  const auto token = gate.begin_config_update();
  ASSERT_TRUE(token);
  auto release = util::fail_guard([&] {
    gate.end_config_update(*token);
  });
  auto launch = connect("launch");
  EXPECT_NE(request(*launch, "/launch?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=0").find("status_code=\"409\""), std::string::npos);
  auto cancel = connect("cancel");
  EXPECT_NE(request(*cancel, "/cancel").find("status_code=\"409\""), std::string::npos);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::configuring);
}

/** @brief Enforce client quit policy and release the pending handshake on allowed cancellation. */
TEST_F(DenbarHttps, ClientQuitHonorsTheRunningAppPolicyAndClearsTheMediaHandshake) {
  const auto apps_file = directory / "apps.json";
  std::ofstream(apps_file) << R"({"env":{},"apps":[{"name":"Cloud","allow-client-quit":false},{"name":"Desktop"}]})";
  auto parsed = proc::parse(apps_file.string());
  ASSERT_TRUE(parsed);
  auto previous = std::move(proc::proc);
  proc::proc = std::move(*parsed);
  const auto restore = util::fail_guard([&] {
    rtsp_stream::terminate_sessions();
    proc::proc.terminate();
    proc::proc = std::move(previous);
  });
  for (const auto &app : proc::proc.get_apps()) {
    SCOPED_TRACE(app.name);
    const int id = std::stoi(app.id);
    auto session = std::make_shared<rtsp_stream::launch_session_t>();
    ASSERT_EQ(proc::proc.execute(id, session), 0);
    ASSERT_EQ(proc::proc.running(), id);
    ASSERT_TRUE(rtsp_stream::launch_session_raise(session));
    auto client = connect("quit-" + app.name);
    const auto result = request(*client, "/cancel");
    EXPECT_NE(result.find("status_code=\"200\""), std::string::npos);
    EXPECT_NE(result.find("<cancel>1</cancel>"), std::string::npos);
    // A new handshake can be queued only if the previous one was removed.
    EXPECT_TRUE(rtsp_stream::launch_session_raise(session));
    rtsp_stream::terminate_sessions();
    if (app.name == "Cloud") {
      EXPECT_EQ(proc::proc.running(), id);
      auto &gate = denbar::session_gate();
      const auto token = gate.begin_config_update();
      ASSERT_TRUE(token);
      auto end_update = util::fail_guard([&] {
        gate.end_config_update(*token);
      });
      auto duplicate = connect("duplicate");
      const auto reply = request(*duplicate, "/launch?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=" + app.id);
      EXPECT_NE(reply.find("An app is already running"), std::string::npos);
      EXPECT_EQ(proc::proc.running(), id);
      auto resume = connect("resume");
      // A valid resume reaches admission for the existing app; the held gate avoids probing local hardware.
      EXPECT_NE(request(*resume, "/resume?rikey=00000000000000000000000000000000&rikeyid=1").find("status_code=\"409\""), std::string::npos);
    } else {
      EXPECT_EQ(proc::proc.running(), 0);
    }
    proc::proc.terminate();
  }
}

/** @brief Require a role-compatible registered application on both admission paths. */
TEST_F(DenbarHttps, RegisteredEntryIsRequiredForCloudLaunchAndResume) {
  const auto original_stream = config::stream;
  auto previous = std::move(proc::proc);
  const auto restore = util::fail_guard([&] {
    config::stream = original_stream;
    proc::proc.terminate();
    proc::proc = std::move(previous);
  });
  const auto apps_file = directory / "apps.json";
  config::stream.file_apps = apps_file.string();
  std::ofstream(apps_file) << R"({"env":{},"apps":[{"name":"Cloud","allow-client-quit":false}]})";
  auto parsed = proc::parse(apps_file.string());
  ASSERT_TRUE(parsed);
  proc::proc = std::move(*parsed);
  const auto cloud_id = proc::proc.get_apps().front().id;
  auto catalog = connect("catalog");
  EXPECT_NE(request(*catalog, "/applist").find("<ID>" + cloud_id + "</ID>"), std::string::npos);
  auto &gate = denbar::session_gate();
  const auto token = gate.begin_config_update();
  ASSERT_TRUE(token);
  const auto end_update = util::fail_guard([&] {
    gate.end_config_update(*token);
  });
  // The held gate prevents accepted requests from starting hardware or executing a command.
  const std::string launch = "/launch?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=";
  for (const auto &id : {std::string("0"), std::string("-1"), std::string("2"), std::string("invalid"), cloud_id + "&appid=" + cloud_id}) {
    auto client = connect("bad-app");
    const auto reply = request(*client, launch + id);
    EXPECT_NE(reply.find("status_code=\"404\""), std::string::npos) << id;
    EXPECT_NE(reply.find("<gamesession>0</gamesession>"), std::string::npos);
  }
  auto registered = connect("registered");
  EXPECT_NE(request(*registered, launch + cloud_id).find("status_code=\"409\""), std::string::npos);
  auto no_app = connect("no-app");
  EXPECT_NE(request(*no_app, "/resume").find("<resume>0</resume>"), std::string::npos);

  config::apply_config_for_test("require_registered_app = enabled\n");
  const auto session = std::make_shared<rtsp_stream::launch_session_t>();
  ASSERT_EQ(proc::proc.execute(std::stoi(cloud_id), session), 0);
  auto running = connect("running-cloud");
  const std::string resume = "/resume?rikey=00000000000000000000000000000000&rikeyid=1";
  EXPECT_NE(request(*running, resume).find("status_code=\"409\""), std::string::npos);
  ASSERT_TRUE(std::filesystem::remove(apps_file));
  EXPECT_NO_THROW(config::apply_config_for_test("require_registered_app = enabled\n"));
  EXPECT_FALSE(std::filesystem::exists(apps_file));
  auto removed = connect("removed-entry");
  EXPECT_NE(request(*removed, resume).find("status_code=\"403\""), std::string::npos);
  EXPECT_EQ(proc::proc.running(), std::stoi(cloud_id));
  proc::proc.terminate();
  std::ofstream(apps_file) << "{";
  auto corrupt = connect("invalid-catalog");
  EXPECT_NE(request(*corrupt, launch + cloud_id).find("status_code=\"404\""), std::string::npos);
  std::ofstream(apps_file) << R"({"env":{},"apps":[{"name":"Desktop"}]})";
  auto desktop = proc::parse(apps_file.string());
  ASSERT_TRUE(desktop);
  proc::proc = std::move(*desktop);
  const auto desktop_id = std::stoi(proc::proc.get_apps().front().id);
  ASSERT_EQ(proc::proc.execute(desktop_id, std::make_shared<rtsp_stream::launch_session_t>()), 0);
  auto unmanaged = connect("old-desktop");
  const auto reply = request(*unmanaged, "/resume?rikey=00000000000000000000000000000000&rikeyid=1");
  EXPECT_NE(reply.find("status_code=\"403\""), std::string::npos);
  EXPECT_NE(reply.find("<resume>0</resume>"), std::string::npos);
  EXPECT_EQ(proc::proc.running(), desktop_id);
  proc::proc.terminate();
  proc::proc.get_apps().clear();
  auto unavailable = connect("catalog-unavailable");
  const auto unavailable_reply = request(*unavailable, "/applist");
  EXPECT_NE(unavailable_reply.find("status_code=\"503\""), std::string::npos);
  EXPECT_EQ(unavailable_reply.find("<AppTitle>"), std::string::npos);
  auto empty = connect("missing-list");
  EXPECT_NE(request(*empty, launch + "0").find("status_code=\"404\""), std::string::npos);
  config::apply_config_for_test("require_registered_app = disabled\n");
  auto legacy = connect("legacy");
  EXPECT_NE(request(*legacy, launch + "0").find("status_code=\"409\""), std::string::npos);
  // An ordinary user can choose the same display name without registering a Denbar game launcher.
  std::ofstream(apps_file) << R"({"env":{},"apps":[{"name":"云游戏","cmd":"custom-game","allow-client-quit":false}]})";
  auto custom = proc::parse(apps_file.string());
  ASSERT_TRUE(custom);
  proc::proc = std::move(*custom);
  auto custom_client = connect("custom-catalog");
  EXPECT_NE(request(*custom_client, "/applist").find("<ID>1811640719</ID>"), std::string::npos);
  auto custom_launch = connect("custom-launch");
  EXPECT_NE(request(*custom_launch, launch + "1811640719").find("status_code=\"409\""), std::string::npos);
}

/** @brief Allow the experimental media tuple to reach the held configuration gate. */
TEST_F(DenbarHttps, Experimental1440p560LaunchPassesMediaValidationBeforeTheConfigurationGate) {
  auto &gate = denbar::session_gate();
  const auto profile_path = directory / "denbar-profiles.json";
  std::ofstream(profile_path) << R"({"schemaVersion":1,"activeProfileId":"lab","profiles":[{
    "schemaVersion":1,"id":"lab","revision":"r1","capture":"ddx","encoder":"nvenc",
    "adapterName":"","outputId":"","requireHardware":true,"allowExperimental":true,
    "allowedModes":[{"codec":"hevc","width":2560,"height":1440,"fps":560,
      "maxBitrateKbps":100000,"qualification":"Experimental","qualificationId":""}]
  }]})";
  auto host = std::make_shared<denbar::host_runtime>(profile_path, gate, [] {
  });
  ASSERT_NE(host->initialize().active, nullptr);
  auto previous_host = denbar::get_host_runtime();
  denbar::set_host_runtime(host);
  auto restore = util::fail_guard([&] {
    denbar::set_host_runtime(previous_host);
  });

  // The initialized runtime holds the gate until startup readiness is confirmed.
  ASSERT_EQ(gate.state(), denbar::admission_state_e::configuring);
  const std::string query = "/launch?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=0&mode=2560x1440x";
  auto allowed = connect("launch-560");
  EXPECT_NE(request(*allowed, query + "560").find("status_code=\"409\""), std::string::npos);
  auto denied = connect("launch-561");
  EXPECT_NE(request(*denied, query + "561").find("status_code=\"400\""), std::string::npos);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::configuring);
}

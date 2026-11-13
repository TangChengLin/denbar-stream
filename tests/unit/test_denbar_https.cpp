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

// local includes
#include "src/config.h"
#include "src/crypto.h"
#include "src/denbar/host.h"
#include "src/denbar/session_policy.h"
#include "src/nvhttp.h"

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
    const auto credentials = crypto::gen_creds("Denbar HTTPS test", 2048);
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
   * @brief Pair a client and finish TLS without sending HTTP yet.
   * @param name Identity expected in the route response.
   * @return Client whose HTTP request can be sent after another client's handshake.
   */
  std::unique_ptr<client_t> connect(const std::string &name) {
    const auto credentials = crypto::gen_creds(name, 2048);
    clients.push_back(nvhttp::test_support::add_client(name, credentials.x509, true));
    auto client = std::make_unique<client_t>();
    client->context.set_verify_mode(boost::asio::ssl::verify_none);
    client->context.use_certificate_chain(boost::asio::buffer(credentials.x509));
    client->context.use_private_key(boost::asio::buffer(credentials.pkey), boost::asio::ssl::context::pem);
    client->socket = std::make_unique<boost::asio::ssl::stream<boost::asio::ip::tcp::socket>>(client->io, client->context);
    client->socket->lowest_layer().connect({boost::asio::ip::address_v4::loopback(), port});
    client->socket->handshake(boost::asio::ssl::stream_base::client);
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

TEST_F(DenbarHttps, InterleavedHandshakesRetainTheirOwnTrustedClientIdentity) {
  auto a = connect("client-a");
  auto b = connect("client-b");
  EXPECT_TRUE(request(*a).ends_with("client-a"));
  EXPECT_TRUE(request(*b).ends_with("client-b"));
}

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

/**
 * @file tests/unit/test_denbar_pairing_window.cpp
 * @brief Exercise lease-scoped pairing over the production management and GameStream sockets.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

// lib includes
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <openssl/x509.h>
#include <Simple-Web-Server/client_https.hpp>
#include <Simple-Web-Server/crypto.hpp>

#ifdef _WIN32
  // lib includes
  #include <rs.h>
  #include <windows.h>

  // local includes
  #include <src/denbar/host.h>
  #include <src/denbar/instance/lease.h>
  #include <src/input.h>
  #include <src/platform/virtualhid_input.h>
#endif

// local includes
#include <src/config.h>
#include <src/confighttp.h>
#include <src/crypto.h>
#include <src/denbar/session_policy.h>
#include <src/globals.h>
#include <src/httpcommon.h>
#include <src/network.h>
#include <src/nvhttp.h>
#include <src/process.h>
// stream.h needs rtsp_stream::launch_session_t from rtsp.h.
#include <src/rtsp.h>
#include <src/stream.h>
#include <src/uuid.h>

namespace {
  using namespace std::chrono_literals;
  using tcp = boost::asio::ip::tcp;  ///< Ephemeral loopback listeners and the synthetic RTSP client.
  using json = nlohmann::json;  ///< Typed management requests and observations.
  constexpr auto window_path = "/api/denbar/pairing-window";  ///< Instance adapter's local pairing endpoint.
  constexpr auto direct_path = "/api/denbar/direct-desktop";  ///< Local operator's direct desktop enrollment endpoint.

  /**
   * @brief Calculate the DER certificate fingerprint an operator obtains from the box.
   * @param pem Public certificate exported by the box.
   * @return Hex encoded SHA-256 certificate digest.
   */
  std::string fingerprint(const std::string &pem) {
    std::array<unsigned char, 32> digest {};
    unsigned int length {};
    if (X509_digest(crypto::x509(pem).get(), EVP_sha256(), digest.data(), &length) != 1 || length != digest.size()) {
      throw std::runtime_error("could not fingerprint fixture certificate");
    }
    return util::hex_vec(digest, true);
  }

  /**
   * @brief Find an ephemeral base with free media and management ports on loopback.
   * @return Base for the fixture's TCP and UDP listeners.
   */
  unsigned short available_base_port() {
    const auto loopback = boost::asio::ip::address_v4::loopback();
    boost::asio::io_context io;
    for (int attempt = 0; attempt < 64; ++attempt) {
      try {
        tcp::acceptor http(io, {loopback, 0});
        const auto base = http.local_endpoint().port();
        if (base <= 1024 - nvhttp::PORT_HTTPS || base > 65535 - rtsp_stream::RTSP_SETUP_PORT) {
          continue;
        }
        tcp::acceptor https(io, {loopback, static_cast<unsigned short>(base + nvhttp::PORT_HTTPS)});
        tcp::acceptor management(io, {loopback, static_cast<unsigned short>(base + confighttp::PORT_HTTPS)});
        tcp::acceptor rtsp(io, {loopback, static_cast<unsigned short>(base + rtsp_stream::RTSP_SETUP_PORT)});
#ifdef _WIN32
        using udp = boost::asio::ip::udp;
        udp::socket video(io, {loopback, static_cast<unsigned short>(base + stream::VIDEO_STREAM_PORT)});
        udp::socket control(io, {loopback, static_cast<unsigned short>(base + stream::CONTROL_PORT)});
        udp::socket audio(io, {loopback, static_cast<unsigned short>(base + stream::AUDIO_STREAM_PORT)});
#endif
        return base;
      } catch (const boost::system::system_error &e) {
        // Windows also reports WSAEACCES for offsets inside excluded port ranges.
        if (e.code() != boost::asio::error::address_in_use && e.code() != boost::asio::error::access_denied) {
          throw;
        }
      }
    }
    throw std::runtime_error("No free GameStream test port range");
  }

  /**
   * @brief Decode a GameStream response's XML root without logging request secrets.
   * @param body Complete HTTP response body.
   * @return Root node containing the native pairing result.
   */
  boost::property_tree::ptree parse_root(const std::string &body) {
    boost::property_tree::ptree xml;
    std::istringstream input(body);
    boost::property_tree::read_xml(input, xml);
    return xml.get_child("root");
  }

  /** @brief Two production listener threads and fresh, test-owned host and box identities. */
  class DenbarPairingWindowWire: public BaseTest {
  protected:
    const config::sunshine_t saved_sunshine {config::sunshine};  ///< Restore the caller's process configuration.
    const config::nvhttp_t saved_nvhttp {config::nvhttp};  ///< Restore the caller's certificate and state paths.
    const config::stream_t saved_stream {config::stream};  ///< Restore the caller's catalog configuration.
    const std::string saved_host_id {http::unique_id};  ///< Host identity restored after private state loading.
    std::optional<proc::proc_t> saved_catalog;  ///< Process manager restored after the discovery request.
    const safe::mail_t saved_mail {mail::man};  ///< Restore the caller's shutdown channel.
    const std::string session_id = uuid_util::uuid_t::generate().string();  ///< Synthetic lease used by the adapter.
    const std::string next_session_id = uuid_util::uuid_t::generate().string();  ///< Fresh lease for the revocation scenario.
    const std::filesystem::path directory = std::filesystem::path(SUNSHINE_TEST_BIN_DIR) / ("pairing-window-" + session_id);  ///< Unique directory for generated identities.
    const std::filesystem::path launcher = directory / "game package" / "denbar-launcher.exe";  ///< Inert marker for the separately installed game launcher.
    const std::filesystem::path box_image = std::filesystem::path(SUNSHINE_SOURCE_DIR) / "src_assets/common/assets/box.png";  ///< Known PNG for checking multi-packet application artwork.
    bool owns_directory {};  ///< Remove only the generated identities created by this fixture.
    const crypto::creds_t box = crypto::gen_creds("pairing-window-box", 2048);  ///< Generated Moonlight credentials.
    std::jthread management_thread;  ///< Production loopback administration listener.
    std::jthread protocol_thread;  ///< Production HTTP pairing and certificate-protected HTTPS listeners.
    std::unique_ptr<SimpleWeb::Client<SimpleWeb::HTTPS>> management;  ///< Authenticated local adapter.
    SimpleWeb::CaseInsensitiveMultimap headers;  ///< Per-fixture Basic and CSRF credentials.
    const std::string password = crypto::rand_alphabet(32);  ///< Ephemeral management secret for the pinned client.

    /** @brief Install temporary identities, start only the networking subsystems and authenticate the adapter. */
    void SetUp() override {
      BaseTest::SetUp();
      owns_directory = std::filesystem::create_directory(directory);
      ASSERT_TRUE(owns_directory);
      const auto host = crypto::gen_creds("localhost", 2048);
      config::nvhttp.cert = (directory / "host.pem").string();
      config::nvhttp.pkey = (directory / "host-key.pem").string();
      config::nvhttp.file_state = (directory / "state.json").string();
      config::nvhttp.origin_web_ui_allowed = "pc";
      config::nvhttp.sunshine_name = "云游戏 & " + std::string(2048, 'x');
      std::ofstream(config::nvhttp.cert) << host.x509;
      std::ofstream(config::nvhttp.pkey) << host.pkey;
      std::ofstream(directory / "box.pem") << box.x509;
      std::ofstream(directory / "box-key.pem") << box.pkey;
      config::sunshine.port = available_base_port();
      config::sunshine.address_family = "ipv4";
      config::sunshine.bind_address = "127.0.0.1";
      config::sunshine.flags.reset(config::flag::FRESH_STATE);
      config::sunshine.flags.reset(config::flag::PIN_STDIN);
      config::sunshine.username = "adapter";
      config::sunshine.salt = crypto::rand_alphabet(16);
      config::sunshine.password = util::hex(crypto::hash(password + config::sunshine.salt)).to_string();
      config::stream.require_registered_app = true;
      config::stream.file_apps = (directory / "apps.json").string();
      ASSERT_TRUE(std::filesystem::create_directory(launcher.parent_path()));
      ASSERT_TRUE(std::ofstream(launcher).good());
      auto catalog = json::parse(R"({"env":{},"apps":[{"name":"云游戏","allow-client-quit":false},{"name":"云桌面","allow-client-quit":false}]})");
      catalog["apps"][0]["cmd"] = '"' + launcher.generic_string() + '"';
      std::ofstream(config::stream.file_apps) << catalog;
      auto parsed = proc::parse(config::stream.file_apps);
      ASSERT_TRUE(parsed);
      saved_catalog.emplace(std::move(proc::proc));
      proc::proc = std::move(*parsed);
      nvhttp::test_support::reset_client_state();
      mail::man = std::make_shared<safe::mail_raw_t>();
      const auto shutdown = mail::man->event<bool>(mail::shutdown);
      protocol_thread = std::jthread(nvhttp::start);
      management_thread = std::jthread(confighttp::start);
      boost::asio::io_context io;
      for (const int offset : {nvhttp::PORT_HTTP, nvhttp::PORT_HTTPS, confighttp::PORT_HTTPS}) {
        boost::system::error_code ec;
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        do {
          tcp::socket probe(io);
          probe.connect({boost::asio::ip::address_v4::loopback(), net::map_port(offset)}, ec);
          if (!ec || shutdown->peek()) {
            break;
          }
          std::this_thread::sleep_for(10ms);
        } while (std::chrono::steady_clock::now() < deadline);
        ASSERT_FALSE(ec) << ec.message();
      }
      management = std::make_unique<SimpleWeb::Client<SimpleWeb::HTTPS>>(destination(confighttp::PORT_HTTPS), true, "", "", config::nvhttp.cert);
      management->config.timeout = 5;
      headers.emplace("Authorization", "Basic " + SimpleWeb::Crypto::Base64::encode(config::sunshine.username + ":" + password));
      headers.emplace("Content-Type", "application/json");
      const auto response = management->request("GET", "/api/csrf-token", "", headers);
      ASSERT_EQ(response->status_code, "200 OK");
      headers.emplace("X-CSRF-Token", json::parse(response->content.string()).at("csrf_token").get<std::string>());
    }

    /** @brief Remove the test window, release all sockets, forget generated trusts and restore global state. */
    void TearDown() override {
      if (protocol_thread.joinable() || management_thread.joinable()) {
        mail::man->event<bool>(mail::shutdown)->raise(true);
      }
      if (protocol_thread.joinable()) {
        protocol_thread.join();
      }
      if (management_thread.joinable()) {
        management_thread.join();
      }
      nvhttp::close_pairing_window(session_id);
      nvhttp::close_pairing_window(next_session_id);
      nvhttp::expire_pair_sessions(std::chrono::steady_clock::time_point::max());
      nvhttp::test_support::reset_client_state();
      if (saved_catalog) {
        proc::proc = std::move(*saved_catalog);
      }
      config::stream = saved_stream;
      http::unique_id = saved_host_id;
      mail::man = saved_mail;
      config::sunshine = saved_sunshine;
      config::nvhttp = saved_nvhttp;
      if (owns_directory) {
        std::filesystem::remove(launcher);
        std::filesystem::remove(launcher.parent_path());
        for (const auto *name : {"host.pem", "host-key.pem", "box.pem", "box-key.pem", "state.json", "apps.json", "instance.db", "profiles.json", "profiles.json.lock"}) {
          std::filesystem::remove(directory / name);
        }
        std::filesystem::remove(directory);
      }
      BaseTest::TearDown();
    }

    /**
     * @brief Construct the local endpoint for a native or management request.
     * @param offset Offset from the allocated GameStream base.
     * @return Hostname from the generated host certificate and the mapped port.
     */
    static std::string destination(int offset) {
      return std::format("localhost:{}", net::map_port(offset));
    }

    /**
     * @brief Query GameStream through a new TLS connection pinned to the test host.
     * @param path Native request path and query string.
     * @param identity Basename of the test-owned certificate and key.
     * @param timeout_seconds Read timeout for requests that may perform encoder probing.
     * @return Parsed GameStream XML root.
     */
    boost::property_tree::ptree box_request(const std::string &path, const std::string &identity = "box", long timeout_seconds = 5) const {
      SimpleWeb::Client<SimpleWeb::HTTPS> client(destination(nvhttp::PORT_HTTPS), true, (directory / (identity + ".pem")).string(), (directory / (identity + "-key.pem")).string(), config::nvhttp.cert);
      client.config.timeout = timeout_seconds;
      return parse_root(client.request("GET", path)->content.string());
    }

    /**
     * @brief Exercise the four native phases as a box, including the host signature and PIN proof.
     * @param pin PIN used by the box's key derivation.
     * @param matches True when the instance supplied the same PIN through its management API.
     * @param trusted True when the completed proof should create a durable client record.
     */
    void exchange(const std::string &pin, bool matches, bool trusted) {
      SimpleWeb::Client<SimpleWeb::HTTP> native(std::format("127.0.0.1:{}", net::map_port(nvhttp::PORT_HTTP)));
      native.config.timeout = 5;
      const auto pair = [&](const std::string &query) {
        return parse_root(native.request("GET", "/pair?uniqueid=fixture-box&" + query)->content.string());
      };
      const auto salt = util::from_hex<std::array<std::uint8_t, 16>>(crypto::rand_alphabet(32, "0123456789abcdef"), true);
      auto reply = pair("phrase=getservercert&devicename=fixture-box&salt=" + util::hex_vec(salt, true) + "&clientcert=" + util::hex_vec(box.x509, true));
      ASSERT_EQ(reply.get<int>("paired"), 1);
      const auto host_cert = crypto::x509(util::from_hex_vec(reply.get<std::string>("plaincert"), true));
      ASSERT_TRUE(host_cert);
      crypto::cipher::ecb_t cipher(crypto::gen_aes_key(salt, pin), false);
      const auto challenge = crypto::rand(16);
      std::vector<std::uint8_t> ciphertext;
      ASSERT_EQ(cipher.encrypt(challenge, ciphertext), 0);
      reply = pair("clientchallenge=" + util::hex_vec(ciphertext, true));
      ASSERT_EQ(reply.get<int>("paired"), 1);
      std::vector<std::uint8_t> proof;
      ASSERT_EQ(cipher.decrypt(util::from_hex_vec(reply.get<std::string>("challengeresponse"), true), proof), 0);
      ASSERT_EQ(proof.size(), 48u);

      const auto secret = crypto::rand(16);
      std::string client_proof(proof.begin() + 32, proof.end());
      client_proof += crypto::signature(crypto::x509(box.x509));
      client_proof += secret;
      const auto digest = crypto::hash(client_proof);
      ASSERT_EQ(cipher.encrypt(std::string(digest.begin(), digest.end()), ciphertext), 0);
      reply = pair("serverchallengeresp=" + util::hex_vec(ciphertext, true));
      ASSERT_EQ(reply.get<int>("paired"), 1);
      const auto server_secret = util::from_hex_vec(reply.get<std::string>("pairingsecret"), true);
      ASSERT_GT(server_secret.size(), 16u);
      ASSERT_TRUE(crypto::verify256(host_cert, server_secret.substr(0, 16), server_secret.substr(16)));
      const auto server_proof = crypto::hash(challenge + std::string(crypto::signature(host_cert)) + server_secret.substr(0, 16));
      EXPECT_EQ(std::equal(server_proof.begin(), server_proof.end(), proof.begin()), matches);

      const auto signature = crypto::sign256(crypto::pkey(box.pkey), secret);
      reply = pair("clientpairingsecret=" + util::hex_vec(secret, true) + util::hex_vec(signature, true));
      EXPECT_EQ(reply.get<int>("paired"), trusted ? 1 : 0);
    }

    /** @brief Wire-level outcomes exercised by the instance adapter. */
    enum class scenario_e {
      paired,  ///< A correct PIN creates a durable identity.
      wrong_pin,  ///< The box cannot prove the PIN.
      persistence_failure,  ///< The correct proof cannot be committed to host state.
      revoke_and_replace,  ///< A new lease follows the revocation of an accepted certificate.
    };

    /**
     * @brief Open a management pairing window and run the protocol through its reconciled outcome.
     * @param scenario Expected protocol and storage behavior.
     * @param desktop Request the interactive desktop through the trusted management adapter.
     */
    void run_window(scenario_e scenario, bool desktop = false) {
      const bool matches = scenario != scenario_e::wrong_pin;
      const bool accepted = matches && scenario != scenario_e::persistence_failure;
      if (scenario == scenario_e::persistence_failure) {
        ASSERT_TRUE(std::filesystem::create_directory(config::nvhttp.file_state));
      } else if (scenario == scenario_e::paired) {
        std::ofstream(config::nvhttp.file_state) << R"({"fixture_marker":"preserve"})";
      }
      const auto baseline = management->request("GET", "/api/clients/list", "", headers);
      ASSERT_TRUE(json::parse(baseline->content.string()).at("named_certs").empty());
      const auto pin = crypto::rand_alphabet(4, "0123456789");
      auto typed_pin = pin;
      if (!matches) {
        typed_pin[0] = pin[0] == '0' ? '1' : '0';
      }
      json open {{"sessionId", session_id}, {"address", "127.0.0.1"}, {"pin", pin}, {"ttlSeconds", 30}};
      if (desktop) {
        open["entryType"] = "desktop";
      }
      const auto opened = management->request("POST", window_path, open.dump(), headers);
      ASSERT_TRUE(opened->status_code == "200 OK" || opened->status_code == "201 Created") << opened->status_code;
      ASSERT_NO_FATAL_FAILURE(exchange(typed_pin, matches, accepted));
      const auto status = management->request("GET", std::string(window_path) + "?sessionId=" + session_id, "", headers);
      ASSERT_EQ(status->status_code, "200 OK");
      const auto result = json::parse(status->content.string());
      ASSERT_EQ(result.at("status"), accepted ? "paired" : "failed");
      EXPECT_EQ(result.at("entryType"), desktop ? "desktop" : "game");
      const auto clients = management->request("GET", "/api/clients/list", "", headers);
      const auto trusted = json::parse(clients->content.string()).at("named_certs");
      if (accepted) {
        ASSERT_EQ(trusted.size(), 1u);
        EXPECT_FALSE(result.at("clientUuid").get<std::string>().empty());
        EXPECT_EQ(trusted.at(0).at("uuid"), result.at("clientUuid"));
        EXPECT_EQ(trusted.at(0).at("entryType"), result.at("entryType"));
        if (scenario == scenario_e::paired) {
          std::ifstream state(config::nvhttp.file_state);
          const auto saved = json::parse(state);
          EXPECT_EQ(saved.at("fixture_marker"), "preserve");
          EXPECT_EQ(saved.at("root").at("named_devices").at(0).at("uuid"), result.at("clientUuid"));
          EXPECT_EQ(saved.at("root").at("named_devices").at(0).at("entryType"), result.at("entryType"));
        }
      } else {
        EXPECT_TRUE(trusted.empty());
        EXPECT_FALSE(result.contains("clientUuid"));
      }

      if (scenario == scenario_e::revoke_and_replace) {
        // Keep the original terminal window in place while revoking only its issued certificate.
        const auto removed = management->request("POST", "/api/clients/unpair", json {{"uuid", result.at("clientUuid")}}.dump(), headers);
        ASSERT_TRUE(json::parse(removed->content.string()).at("status").get<bool>());
        json next = open;
        next["sessionId"] = next_session_id;
        next["pin"] = crypto::rand_alphabet(4, "0123456789");
        const auto replacement = management->request("POST", window_path, next.dump(), headers);
        ASSERT_TRUE(replacement->status_code.starts_with("2")) << replacement->status_code;
        EXPECT_EQ(json::parse(replacement->content.string()).at("status"), "waiting");
      } else {
        const auto closed = management->request("DELETE", window_path, json {{"sessionId", session_id}}.dump(), headers);
        ASSERT_TRUE(closed->status_code.starts_with("2")) << closed->status_code;
      }
      // The new TLS connection must authenticate with only the previously presented box certificate.
      if (scenario == scenario_e::paired) {
        nvhttp::test_support::reset_client_state();
        nvhttp::test_support::reload_client_state();
      }
      SimpleWeb::Client<SimpleWeb::HTTPS> reconnect(destination(nvhttp::PORT_HTTPS), true, (directory / "box.pem").string(), (directory / "box-key.pem").string(), config::nvhttp.cert);
      reconnect.config.timeout = 5;
      const auto again = parse_root(reconnect.request("GET", "/pair?uniqueid=fixture-box&phrase=pairchallenge")->content.string());
      const bool may_discover = scenario == scenario_e::paired;
      EXPECT_EQ(again.get<int>("<xmlattr>.status_code"), may_discover ? 200 : 401);
      EXPECT_EQ(again.get<int>("paired", 0), may_discover ? 1 : 0);
      if (may_discover) {
        const auto apps = parse_root(reconnect.request("GET", "/applist?uniqueid=fixture-box")->content.string());
        ASSERT_EQ(apps.get<int>("<xmlattr>.status_code"), 200);
        ASSERT_EQ(apps.count("App"), 1u);
        const std::string allowed = desktop ? "7608024" : "1811640719";
        const std::string other = desktop ? "1811640719" : "7608024";
        EXPECT_EQ(apps.get<std::string>("App.AppTitle"), desktop ? "云桌面" : "云游戏");
        EXPECT_EQ(apps.get<std::string>("App.ID"), allowed);
        auto &gate = denbar::session_gate();
        const auto token = gate.begin_config_update();
        ASSERT_TRUE(token);
        const auto unlock = util::fail_guard([&] {
          gate.end_config_update(*token);
        });
        const auto status_code = [&](const std::string &path) {
          return parse_root(reconnect.request("GET", path)->content.string()).get<int>("<xmlattr>.status_code");
        };
        const std::string params = "?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=";
        EXPECT_EQ(status_code("/launch" + params + other), 404);
        EXPECT_EQ(status_code("/launch" + params + allowed), 409);  // Authorized, then blocked by the held gate.
        const auto denied_asset = reconnect.request("GET", "/appasset?appid=" + other);
        EXPECT_EQ(denied_asset->status_code, "404 Not Found");
        const auto denied_length = denied_asset->header.find("Content-Length");
        ASSERT_NE(denied_length, denied_asset->header.end());
        EXPECT_EQ(denied_length->second, "0");
        if (!desktop) {
          ASSERT_TRUE(std::filesystem::remove(launcher));
          const auto missing = parse_root(reconnect.request("GET", "/applist")->content.string());
          EXPECT_EQ(missing.get<int>("<xmlattr>.status_code"), 503);
          EXPECT_EQ(missing.count("App"), 0u);
          EXPECT_EQ(status_code("/launch" + params + allowed), 503);
          EXPECT_EQ(status_code("/launch" + params + other), 404);

          // Model an already-running game without executing a program or touching the registered catalog on disk.
          proc::proc.get_apps().front().cmd.clear();
          ASSERT_EQ(proc::proc.execute(1811640719, std::make_shared<rtsp_stream::launch_session_t>()), 0);
          const auto end_game = util::fail_guard([] {
            proc::proc.terminate();
          });
          const auto resumable = parse_root(reconnect.request("GET", "/applist")->content.string());
          EXPECT_EQ(resumable.get<int>("<xmlattr>.status_code"), 200);
          ASSERT_EQ(resumable.count("App"), 1u);
          EXPECT_EQ(resumable.get<std::string>("App.ID"), allowed);
          EXPECT_EQ(status_code("/resume" + params + allowed), 409);
        }
        ASSERT_EQ(proc::proc.execute(7608024, std::make_shared<rtsp_stream::launch_session_t>()), 0);
        const auto end_desktop = util::fail_guard([] {
          proc::proc.terminate();
        });
        const auto discovery = reconnect.request("GET", "/serverinfo?uniqueid=fixture-box");
        const auto body = discovery->content.string();
        const auto length = discovery->header.find("Content-Length");
        ASSERT_NE(length, discovery->header.end()) << "/serverinfo received " << body.size() << " bytes, closing tag present: " << (body.find("</root>") != std::string::npos);
        EXPECT_EQ(length->second, std::to_string(body.size()));
        const auto connection = discovery->header.find("Connection");
        ASSERT_NE(connection, discovery->header.end());
        EXPECT_EQ(connection->second, "close");
        const auto info = parse_root(body);
        EXPECT_EQ(info.get<std::string>("hostname"), config::nvhttp.sunshine_name);
        EXPECT_EQ(info.get<int>("currentgame"), desktop ? 7608024 : 0);
        EXPECT_EQ(status_code("/resume" + params + other), 403);
        EXPECT_EQ(status_code("/resume" + params + allowed), desktop ? 409 : 403);
        EXPECT_EQ(status_code("/cancel"), desktop ? 409 : 403);
      }
    }
  };

#ifdef _WIN32
  /**
   * @brief Send one encrypted RTSP request to the pending desktop and authenticate the response.
   * @param secret Per-launch random material known only to the synthetic client and the media fixture.
   * @param url Same-host encrypted RTSP address returned by the launch handler.
   * @param start_stream Send ANNOUNCE after DESCRIBE to activate the actual session workers.
   */
  void encrypted_desktop_request(const std::string &secret, const std::string &url, bool start_stream = false) {
    using header_t = rtsp_stream::encrypted_rtsp_header_t;
    const auto port = net::map_port(rtsp_stream::RTSP_SETUP_PORT);
    ASSERT_EQ(url, std::format("rtspenc://127.0.0.1:{}", port));
    const std::string body =
      "v=0\r\ns=DenbarTest\r\na=x-nv-audio.surround.numChannels:2\r\n"
      "a=x-nv-audio.surround.channelMask:3\r\na=x-nv-audio.surround.AudioQuality:1\r\n"
      "a=x-nv-video[0].packetSize:1392\r\na=x-nv-video[0].clientViewportHt:1080\r\n"
      "a=x-nv-video[0].clientViewportWd:1920\r\na=x-nv-video[0].maxFPS:60\r\n"
      "a=x-nv-vqos[0].bw.maximumBitrateKbps:16000\r\na=x-nv-video[0].videoEncoderSlicesPerFrame:1\r\n"
      "a=x-nv-video[0].maxNumReferenceFrames:1\r\na=x-nv-vqos[0].bitStreamFormat:1\r\n"
      "a=x-ml-video.configuredBitrateKbps:20000\r\na=x-nv-general.useReliableUdp:13\r\n"
      "a=x-ss-general.encryptionEnabled:7\r\n";
    const std::uint32_t sequence = start_stream ? 2 : 1;
    const auto request = start_stream ?
                           std::format("ANNOUNCE {} RTSP/1.0\r\nCSeq: 2\r\nContent-Type: application/sdp\r\nContent-Length: {}\r\n\r\n{}", url, body.size(), body) :
                           "DESCRIBE " + url + " RTSP/1.0\r\nCSeq: 1\r\nAccept: application/sdp\r\n\r\n";
    const crypto::aes_t key(secret.begin(), secret.end());
    crypto::cipher::gcm_t cipher(key, false);
    crypto::aes_t iv(12);
    iv[0] = sequence;
    iv[10] = 'C';
    iv[11] = 'R';
    header_t sent {util::endian::big<std::uint32_t>(header_t::ENCRYPTED_MESSAGE_TYPE_BIT | request.size()), util::endian::big<std::uint32_t>(sequence), {}};
    std::vector<std::uint8_t> payload(request.size());
    ASSERT_EQ(cipher.encrypt(request, sent.tag.data(), payload.data(), &iv), static_cast<int>(payload.size()));
    tcp::iostream peer;
    peer.expires_after(5s);
    const auto until = std::chrono::steady_clock::now() + 5s;
    do {
      peer.clear();
      peer.connect("127.0.0.1", std::to_string(port));
      if (peer) {
        break;
      }
      std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < until);
    ASSERT_TRUE(peer);
    peer.write(reinterpret_cast<const char *>(&sent), sizeof(sent));
    peer.write(reinterpret_cast<const char *>(payload.data()), payload.size());
    peer.flush();
    header_t received {};
    ASSERT_TRUE(peer.read(reinterpret_cast<char *>(&received), sizeof(received)));
    ASSERT_TRUE(received.is_encrypted());
    ASSERT_EQ(util::endian::big<std::uint32_t>(received.sequenceNumber), sequence);
    ASSERT_LT(received.payload_length(), 65536u);
    std::string ciphertext(received.tag.begin(), received.tag.end());
    ciphertext.resize(received.tag.size() + received.payload_length());
    ASSERT_TRUE(peer.read(ciphertext.data() + received.tag.size(), received.payload_length()));
    iv[10] = 'H';
    std::vector<std::uint8_t> plaintext;
    ASSERT_EQ(cipher.decrypt(ciphertext, plaintext, &iv), 0);
    const std::string response(plaintext.begin(), plaintext.end());
    ASSERT_TRUE(response.starts_with("RTSP/1.0 200"));
    if (start_stream) {
      return;
    }
    // Bit 0 is control v2, bit 1 video and bit 2 audio.
    EXPECT_TRUE(response.contains("a=x-ss-general.encryptionSupported:7\n"));
    EXPECT_TRUE(response.contains("a=x-ss-general.encryptionRequested:7\n"));
  }

  constexpr std::string_view synthetic_video = "synthetic transport frame";  ///< A marker, never a captured or encoded desktop.
  constexpr std::string_view synthetic_audio = "synthetic audio";  ///< A marker for the encrypted audio path.

  /**
   * @brief Queue one test payload per worker without touching the display, microphone or system audio.
   * @param channel Session allocated by the production RTSP server.
   * @param video_worker True for the video capture boundary.
   */
  void synthetic_capture(stream::session_t *channel, bool video_worker) {
    if (video_worker) {
      auto packet = std::make_unique<video::packet_raw_generic>(std::vector<std::uint8_t>(synthetic_video.begin(), synthetic_video.end()), 1, true);
      packet->channel_data = channel;
      packet->frame_timestamp = std::chrono::steady_clock::now();
      mail::man->queue<video::packet_t>(mail::video_packets)->raise(std::move(packet));
    } else {
      audio::buffer_t sample {synthetic_audio.size()};
      std::copy(synthetic_audio.begin(), synthetic_audio.end(), sample.begin());
      mail::man->queue<audio::packet_t>(mail::audio_packets)->raise(channel, std::move(sample));
    }
  }

  /**
   * @brief Complete a real ENet handshake on the loopback control port.
   * @param host Fixture-owned peer that remains live through revocation.
   */
  void connect_control(net::host_t &host) {
    ENetAddress client {}, server {};
    host = net::host_create(net::IPV4, client, 0);
    ASSERT_TRUE(host);
    ASSERT_EQ(enet_address_set_host(&server, "127.0.0.1"), 0);
    ASSERT_EQ(enet_address_set_port(&server, net::map_port(stream::CONTROL_PORT)), 0);
    ASSERT_NE(enet_host_connect(host.get(), &server, 1, 0), nullptr);
    ENetEvent event {};
    ASSERT_EQ(enet_host_service(host.get(), &event, 3000), 1);
    ASSERT_EQ(event.type, ENET_EVENT_TYPE_CONNECT);
    enet_host_flush(host.get());
  }

  /**
   * @brief Request one local audio or video datagram and verify encryption with the resumed session key.
   * @param secret Fresh key known only to the two synthetic endpoints.
   * @param video_worker Select the video stream instead of the audio stream.
   */
  void receive_encrypted_payload(const std::string &secret, bool video_worker) {
    using udp = boost::asio::ip::udp;
    boost::asio::io_context io;
    const auto loopback = boost::asio::ip::address_v4::loopback();
    udp::socket peer(io, udp::endpoint(loopback, 0));
    peer.connect({loopback, net::map_port(video_worker ? stream::VIDEO_STREAM_PORT : stream::AUDIO_STREAM_PORT)});
    const auto limit = std::chrono::steady_clock::now() + 3s;
    while (!peer.available() && std::chrono::steady_clock::now() < limit) {
      peer.send(boost::asio::buffer("PING", 4));
      std::this_thread::sleep_for(10ms);
    }
    ASSERT_GT(peer.available(), 0u);
    std::string packet(2048, '\0');
    packet.resize(peer.receive(boost::asio::buffer(packet)));
    const crypto::aes_t key(secret.begin(), secret.end());
    if (video_worker) {
      // Video has a 12-byte IV and a 4-byte frame number before the GCM tag and RTP data.
      ASSERT_GT(packet.size(), 32u);
      crypto::aes_t iv(packet.begin(), packet.begin() + 12);
      ASSERT_EQ(iv[11], 'V');
      crypto::cipher::gcm_t cipher(key, false);
      std::vector<std::uint8_t> plaintext;
      ASSERT_EQ(cipher.decrypt(std::string_view(packet).substr(16), plaintext, &iv), 0);
      EXPECT_TRUE(std::string_view(reinterpret_cast<const char *>(plaintext.data()), plaintext.size()).contains(synthetic_video));
    } else {
      // The first audio packet uses the big-endian key ID and a zero RTP sequence.
      crypto::aes_t iv(16);
      iv[3] = 2;
      crypto::cipher::cbc_t cipher(key);
      std::array<std::uint8_t, 32> encrypted {};
      const auto bytes = cipher.encrypt(synthetic_audio, encrypted.data(), &iv);
      ASSERT_GT(bytes, 0);
      ASSERT_EQ(packet.size(), 12u + bytes);
      EXPECT_TRUE(std::equal(encrypted.begin(), encrypted.begin() + bytes, reinterpret_cast<const std::uint8_t *>(packet.data() + 12)));
    }
  }

  /** @brief Send the very same preparation through the journal and real management sockets before and after restart. */
  TEST_F(DenbarPairingWindowWire, InstanceReplayAcrossRestartOpensOneRealWindowThenDeniesOldClient) {
    using namespace denbar::instance;
    reed_solomon_init();
    const auto previous_runtime = denbar::get_host_runtime();
    const auto candidate = json::parse(std::ifstream(std::filesystem::path(SUNSHINE_SOURCE_DIR) / "docs/denbar/j1-desktop-profile.example.json"));
    const auto profiles = directory / "profiles.json";
    std::ofstream(profiles) << json {{"schemaVersion", 1}, {"activeProfileId", candidate.at("id")}, {"profiles", json::array({candidate})}};
    auto runtime = std::make_shared<denbar::host_runtime>(profiles, denbar::session_gate(), [] {
    });
    const auto profile = runtime->initialize().active;
    ASSERT_TRUE(profile);
    ASSERT_EQ(profile->allowed_modes.size(), 1u);
    EXPECT_EQ(profile->allowed_modes.front().qualification, "Experimental");
    EXPECT_TRUE(denbar::validate_request(*profile, {"hevc", 1920, 1080, 60, 20000}));
    EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 1920, 1080, 60, 20001}));
    EXPECT_FALSE(denbar::validate_request(*profile, {"h264", 1920, 1080, 60, 20000}));
    EXPECT_FALSE(denbar::validate_launch(*profile, 1920, 1080, 120, false));
    // Complete the fixture's startup barrier only. The desktop and encoder remain synthetic.
    for (const auto component : {denbar::ready_component_e::video, denbar::ready_component_e::http, denbar::ready_component_e::https, denbar::ready_component_e::rtsp, denbar::ready_component_e::management}) {
      runtime->ready(component);
    }
    ASSERT_EQ(denbar::session_gate().state(), denbar::admission_state_e::idle);
    const auto previous_hevc = video::active_hevc_mode;
    video::active_hevc_mode = 2;
    denbar::set_host_runtime(runtime);
    stream::session::set_capture_hook(synthetic_capture);
    auto restore_runtime = util::fail_guard([&] {
      stream::session::set_capture_hook(nullptr);
      denbar::set_host_runtime(previous_runtime);
      video::active_hevc_mode = previous_hevc;
    });
    config::stream.ping_timeout = 10s;
    auto platform = platf::input();
    ASSERT_TRUE(platform);
    platf::virtualhid::get_input_context(platform) = platf::virtualhid::input_context_t {lvh::BackendKind::fake};
    input::testing::set_platform_input(std::move(platform));
    const auto reset_input = util::fail_guard([] {
      input::testing::set_platform_input({});
    });
    std::ofstream(config::nvhttp.file_state) << R"({"fixture":true})";
    config::stream.lan_encryption_mode = config::ENCRYPTION_MODE_MANDATORY;
    config::stream.wan_encryption_mode = config::ENCRYPTION_MODE_MANDATORY;
    std::ifstream input(config::nvhttp.cert);
    const std::string pem {std::istreambuf_iterator<char>(input), {}};
    const auto transport = test_loopback(::fingerprint(pem), config::sunshine.username, password, net::map_port(confighttp::PORT_HTTPS));
    const auto pin = "0" + crypto::rand_alphabet(3, "0123456789");
    const auto session_id_ulid = new_id();
    std::string paired_uuid;
    std::string authority_uuid;
    int freezes {}, revoke_reports {};
    int posts {}, deletes {}, unpairs {}, closes {}, receipts {}, opened {}, authorized {}, refusals {}, reviews {};
    local_media_client_t media([&](const auto &method, const auto &target, const json &body, const auto &token) {
      if (method == "POST" && target == window_path) {
        ++posts;
        const json expected {{"sessionId", session_id_ulid}, {"address", "192.0.2.2"}, {"pin", pin}, {"ttlSeconds", 60}, {"entryType", "desktop"}};
        EXPECT_TRUE(body == expected);
        EXPECT_FALSE(token.empty());
        EXPECT_EQ(receipts, 1);
        // Translate the simulated LAN only at the test socket boundary. Production rejects loopback sources.
        auto local = body;
        local["address"] = "127.0.0.1";
        return transport(method, target, local, token);
      }
      if (method == "DELETE" && target == window_path) {
        ++deletes;
        EXPECT_TRUE(body.size() == 1 && body.at("sessionId") == session_id_ulid);
        EXPECT_EQ(authorized, 1);
        EXPECT_EQ(freezes, 1);
      } else if (method == "POST" && target == "/api/clients/unpair") {
        ++unpairs;
        EXPECT_TRUE(body.size() == 1 && body.at("uuid") == paired_uuid);
        EXPECT_EQ(deletes, 1);
      } else if (method == "POST" && target == "/api/apps/close") {
        ++closes;
        EXPECT_TRUE(body.is_null());
        EXPECT_EQ(refusals, 2);
        EXPECT_EQ(revoke_reports, 1);
      }
      return transport(method, target, body, token);
    });
    const auto idle = media.observe();
    ASSERT_EQ(idle.at("persistent"), true);
    ASSERT_EQ(idle.at("inputReady"), true);
    ASSERT_EQ(idle.at("inputInitialized"), true);
    host_t host {"fixture", new_id(), idle.at("hostId"), "192.0.2.1", ::fingerprint(pem), "192.0.2.2", "tester", "1", "", true, true, true, true, true};
    host.http_port = net::map_port(nvhttp::PORT_HTTP);
    host.https_port = net::map_port(nvhttp::PORT_HTTPS);
    ASSERT_EQ(idle.at("mediaSha256"), host.certificate);
    SimpleWeb::Client<SimpleWeb::HTTP> discovery(destination(nvhttp::PORT_HTTP));
    discovery.config.timeout = 5;
    const auto info = parse_root(discovery.request("GET", "/serverinfo")->content.string());
    ASSERT_EQ(info.get<int>("<xmlattr>.status_code"), 200);
    EXPECT_EQ(info.get<std::string>("uniqueid"), host.host);
    EXPECT_EQ(info.get<std::string>("LocalIP"), "127.0.0.1");
    EXPECT_EQ(info.get<unsigned>("ExternalPort"), host.http_port);
    EXPECT_EQ(info.get<unsigned>("HttpsPort"), host.https_port);
    EXPECT_EQ(info.get<int>("PairStatus"), 0);
    const auto started = utc_ms();
    context_t ctx {new_id(), session_id_ulid, new_id(), host.boot, host.asset, host.host, host.tester, host.source, boost::algorithm::to_lower_copy(::fingerprint(box.x509)), "LAB_DESKTOP", "desktop", "7608024", host.desktop, started + 120000, 120};
    host.registration = desktop_registration_t {"LAB_1080P60", ctx.client};
    ctx.terms = desktop_terms_t {new_id(), "LAB_1080P60", started + 90000, started + 60000};
    auto cleanup = util::fail_guard([&] {
      nvhttp::test_support::use_synthetic_display(false);
      rtsp_stream::terminate_sessions_by_cert(box.x509);
      proc::proc.terminate();
      nvhttp::close_pairing_window(ctx.session);
    });
    auto command = envelope("cmd.prepare", {{"commandId", ctx.command}, {"sessionId", ctx.session}, {"gameId", ctx.game}, {"pin", pin}});
    command["ts"] = started;
    const auto key = crypto::rand(32);
    const auto ledger = directory / "instance.db";
    lab_t lab;
    lab.negotiated = true;
    lab.evidence = [](const host_t &, const json &) {
      return true;
    };
    lab.context = [&](const std::string &id, const std::string &session) {
      EXPECT_EQ(id, ctx.command);
      EXPECT_EQ(session, ctx.session);
      return ctx;
    };
    lab.report = [&](const binding_t &owner, std::string_view phase) {
      EXPECT_EQ(owner.session, ctx.session);
      EXPECT_EQ(owner.attempt, ctx.terms->attempt);
      if (phase == "window_open") {
        ++opened;
        EXPECT_EQ(receipts, 1);
        EXPECT_EQ(started + 60000, owner.deadline);
        EXPECT_LE(owner.deadline, ctx.expires);
        return owner.uuid.empty() && media.window(owner.session).body.at("status") == "waiting";
      }
      if (phase == "revoked") {
        ++revoke_reports;
        return owner.uuid == authority_uuid && unpairs == 1 && refusals == 1 && closes == 0 && freezes == 1 && media.clients().empty();
      }
      if (phase != "authorized") {
        return false;
      }
      ++authorized;
      paired_uuid = media.window(owner.session).body.at("clientUuid").get<std::string>();
      authority_uuid = boost::algorithm::to_lower_copy(paired_uuid);
      return !paired_uuid.empty() && owner.uuid == authority_uuid;
    };
    lab.freeze = [&](const binding_t &owner) {
      ++freezes;
      if (owner.uuid != paired_uuid || paired_uuid.empty() || !nvhttp::set_client_enabled(paired_uuid, false)) {
        return false;
      }
      rtsp_stream::terminate_sessions_by_cert(box.x509);
      const auto disabled = media.clients();
      const auto stopped = media.observe();
      return disabled.size() == 1 && disabled.front().at("uuid") == paired_uuid && disabled.front().at("enabled") == false &&
             stopped.at("streams") == 0 && stopped.at("inputsIdle") == true;
    };
    std::vector<json> events;
    lab.event = [&](const json &message) {
      EXPECT_EQ(message.at("type"), "event");
      EXPECT_EQ(message.at("payload").at("sessionId"), ctx.session);
      events.push_back({{"kind", message.at("payload").at("kind")}, {"reason", message.at("payload").at("reason")}, {"utcMs", message.at("ts")}});
    };
    lab.save_required = [](const binding_t &) {
      return false;
    };
    int old_catalog_status {}, old_discovery_status {};
    lab.denied = [&](const binding_t &owner) {
      ++refusals;
      EXPECT_EQ(owner.uuid, paired_uuid);
      EXPECT_EQ(unpairs, 1);
      nvhttp::test_support::reset_client_state();
      nvhttp::test_support::reload_client_state();
      old_catalog_status = box_request("/applist").get<int>("<xmlattr>.status_code");
      old_discovery_status = box_request("/serverinfo?uniqueid=fixture-box").get<int>("<xmlattr>.status_code");
      return media.clients().empty() && old_catalog_status == 401 && old_discovery_status == 401;
    };
    lab.manual_review = [&](const binding_t &, const cleanup_t &proof) {
      ++reviews;
      EXPECT_EQ(closes, 1);
      return proof.complete();
    };
    const auto deliver = [&](command_journal_t &journal, lease_t &lease, const json &raw) {
      const auto frame = inbound(raw.dump());
      const auto result = journal.dispatch(frame, [&](const json &) {
        ++receipts;
      },
                                           [&](bool replay) {
                                             return lease.execute(frame, replay);
                                           });
      return result.at("success").get<bool>();
    };
    {
      command_journal_t journal(ledger, key, true);
      lease_t lease(journal, media, lab, [&] {
        return host;
      },
                    [&] {
                      return opened ? utc_ms() : started;
                    });
      ASSERT_TRUE(deliver(journal, lease, command));
      EXPECT_EQ(opened, 1);
      EXPECT_EQ(authorized, 0);
      command["id"] = new_id();
      ASSERT_TRUE(deliver(journal, lease, command));
    }
    command_journal_t journal(ledger, key);
    lease_t lease(journal, media, lab, [&] {
      return host;
    },
                  [&] {
                    return opened ? utc_ms() : started;
                  });
    ASSERT_TRUE(lease.reconcile());
    command["id"] = new_id();
    ASSERT_TRUE(deliver(journal, lease, command));
    EXPECT_EQ(posts, 1);
    EXPECT_EQ(receipts, 3);
    EXPECT_EQ(opened, 1);
    EXPECT_EQ(authorized, 0);
    ASSERT_NO_FATAL_FAILURE(exchange(pin, true, true));
    ASSERT_TRUE(lease.poll());
    ASSERT_TRUE(lease.poll());
    ASSERT_EQ(authorized, 1);
    const auto paired_info = box_request("/serverinfo?uniqueid=fixture-box");
    EXPECT_EQ(paired_info.get<std::string>("uniqueid"), host.host);
    EXPECT_EQ(paired_info.get<int>("PairStatus"), 1);
    const auto apps = box_request("/applist");
    EXPECT_EQ(apps.get<int>("<xmlattr>.status_code"), 200);
    EXPECT_EQ(apps.count("App"), 1u);
    EXPECT_EQ(apps.get<std::string>("App.ID"), "7608024");
    // Use the real launch route and RTSP admission without changing displays or driving the machine's encoder.
    nvhttp::test_support::use_synthetic_display(true);
    const auto secret = crypto::rand(16);
    const auto args = "?uniqueid=fixture-box&mode=1920x1080x60&localAudioPlayMode=0&rikey=" + util::hex_vec(secret, true) + "&rikeyid=1&appid=";
    EXPECT_EQ(box_request("/launch" + args + "1811640719&corever=1").get<int>("<xmlattr>.status_code"), 404);
    EXPECT_EQ(box_request("/launch" + args + "7608024").get<int>("<xmlattr>.status_code"), 403);
    const auto launch = box_request("/launch" + args + "7608024&corever=1");
    ASSERT_EQ(launch.get<int>("<xmlattr>.status_code"), 200);
    EXPECT_EQ(launch.get<int>("gamesession"), 1);
    // Restart the test io_context after any earlier timer fixture. This pending launch owns a live timer.
    rtsp_stream::poll_pending_callbacks();
    std::jthread rtsp(rtsp_stream::start);
    auto stop_listener = util::fail_guard([&] {
      mail::man->event<bool>(mail::shutdown)->raise(true);
      rtsp.join();
      rtsp_stream::poll_pending_callbacks();
    });
    ASSERT_NO_FATAL_FAILURE(encrypted_desktop_request(secret, launch.get<std::string>("sessionUrl0")));
    const auto pending = media.observe();
    EXPECT_EQ(pending.at("appId"), ctx.app);
    EXPECT_EQ(pending.at("appOwner"), ctx.session);
    EXPECT_EQ(pending.at("idle"), false);
    EXPECT_EQ(pending.at("connected"), false);
    ASSERT_TRUE(lease.poll());
    ASSERT_TRUE(events.empty());
    // Abandon the first RTSP reservation without losing this desktop lease or opening another window.
    rtsp_stream::terminate_sessions_by_cert(box.x509);
    const auto resumed_secret = crypto::rand(16);
    const auto resume_args = "/resume?uniqueid=fixture-box&mode=1920x1080x60&localAudioPlayMode=0&rikey=" + util::hex_vec(resumed_secret, true) + "&rikeyid=2&appid=";
    EXPECT_EQ(box_request(resume_args + "1811640719&corever=1").get<int>("<xmlattr>.status_code"), 403);
    EXPECT_EQ(box_request(resume_args + "7608024").get<int>("<xmlattr>.status_code"), 403);
    const auto resumed = box_request(resume_args + "7608024&corever=1");
    ASSERT_EQ(resumed.get<int>("<xmlattr>.status_code"), 200);
    ASSERT_EQ(resumed.get<int>("resume"), 1);
    const auto url = resumed.get<std::string>("sessionUrl0");
    ASSERT_EQ(url, launch.get<std::string>("sessionUrl0"));
    ASSERT_NO_FATAL_FAILURE(encrypted_desktop_request(resumed_secret, url));
    ASSERT_NO_FATAL_FAILURE(encrypted_desktop_request(resumed_secret, url, true));
    ASSERT_EQ(media.observe().at("streams"), 1);
    ASSERT_TRUE(lease.poll());
    ASSERT_TRUE(events.empty());
    net::host_t control;
    ASSERT_NO_FATAL_FAILURE(connect_control(control));
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (events.empty() && std::chrono::steady_clock::now() < deadline) {
      ASSERT_TRUE(lease.poll());
      std::this_thread::sleep_for(10ms);
    }
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events.front().at("kind"), "CLIENT_CONNECTED");
    EXPECT_EQ(events.front().at("reason"), "enet_control");
    const auto connected = media.observe();
    ASSERT_EQ(connected.at("connected"), true);
    ASSERT_EQ(connected.at("frameSent"), false);
    ASSERT_EQ(connected.at("inputsIdle"), false);
    ASSERT_EQ(connected.at("certificateSha256"), ::fingerprint(box.x509));
    ASSERT_EQ(connected.at("runId"), json::parse(runtime->diagnostics_json()).at("runId"));
    ASSERT_NO_FATAL_FAILURE(receive_encrypted_payload(resumed_secret, false));
    ASSERT_TRUE(lease.poll());
    ASSERT_EQ(events.size(), 1u);
    ASSERT_NO_FATAL_FAILURE(receive_encrypted_payload(resumed_secret, true));
    ASSERT_TRUE(lease.poll());
    ASSERT_TRUE(lease.poll());
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events.back().at("kind"), "FIRST_FRAME");
    EXPECT_EQ(events.back().at("reason"), "complete_video_send");
    const auto sending = media.observe();
    EXPECT_EQ(sending.at("frameSent"), true);
    EXPECT_EQ(sending.at("runId"), connected.at("runId"));
    const auto diagnostics = json::parse(runtime->diagnostics_json());
    EXPECT_EQ(diagnostics.at("requestedMedia"), (json {{"codec", "hevc"}, {"width", 1920}, {"height", 1080}, {"targetFps", 60}, {"bitrateKbps", 20000}}));
    EXPECT_TRUE(diagnostics.at("encoderConfiguration").is_null());
    // D1 must have withdrawn the original client before a generic recycle can close the desktop.
    const desktop_update_t withdrawal {desktop_action_e::revoke, {ctx.command, ctx.session, ctx.lease, ctx.boot, ctx.role, authority_uuid, 0, ctx.terms->attempt}, 0};
    ASSERT_TRUE(lease.apply(withdrawal));
    ASSERT_TRUE(lease.apply(withdrawal));
    EXPECT_EQ(freezes, 1);
    EXPECT_EQ(revoke_reports, 1);
    ASSERT_EQ(unpairs, 1);
    ASSERT_EQ(refusals, 1);
    ASSERT_TRUE(media.clients().empty());
    EXPECT_EQ(closes, 0);
    const auto recycle = envelope("cmd.recycle", {{"commandId", new_id()}, {"sessionId", ctx.session}});
    ASSERT_TRUE(deliver(journal, lease, recycle));
    EXPECT_TRUE(deliver(journal, lease, recycle));
    auto terminal = withdrawal;
    terminal.action = desktop_action_e::closed;
    ASSERT_TRUE(lease.apply(terminal));
    EXPECT_TRUE(journal.checkpoint().value("terminal", false));
    const auto evidence_by_kind = journal.checkpoint().at("lastMediaEvents");
    ASSERT_EQ(evidence_by_kind.size(), 3u);
    for (const auto &row : evidence_by_kind) {
      EXPECT_EQ(row.at("runId"), connected.at("runId"));
      EXPECT_EQ(row.at("sessionId"), ctx.session);
    }
    EXPECT_EQ(evidence_by_kind.at("CLIENT_DISCONNECTED").at("reason"), "withdrawal_verified");
    EXPECT_EQ(deletes, 1);
    EXPECT_EQ(unpairs, 1);
    EXPECT_EQ(refusals, 2);
    EXPECT_EQ(reviews, 1);
    EXPECT_EQ(closes, 1);
    EXPECT_EQ(receipts, 5);
    EXPECT_EQ(posts, 1);
    EXPECT_TRUE(media.clients().empty());
    const auto after = media.observe();
    EXPECT_EQ(after.at("appId"), "0");
    EXPECT_EQ(after.at("streams"), 0);
    EXPECT_EQ(after.at("idle"), true);
    EXPECT_EQ(after.at("inputsIdle"), true);
    EXPECT_EQ(after.at("pairingIdle"), true);
    EXPECT_FALSE(lease.recheck(ctx.session, ctx.lease, host.boot, host.tester));
    EXPECT_FALSE(lease.available());
    RecordProperty("d1RevokedBeforeRecycle", revoke_reports);
    RecordProperty("d1LocalDisconnect", 1);
    // Only synthetic transport evidence is exportable. No raw request, credentials or local paths.
    const json evidence {
      {"scope", "loopback, synthetic audio and video, no hardware qualification"},
      {"requested", diagnostics.at("requestedMedia")},
      {"encoderConfiguration", diagnostics.at("encoderConfiguration")},
      {"windowPosts", posts},
      {"windowReports", opened},
      {"authorizations", authorized},
      {"runId", connected.at("runId")},
      {"events", events},
      {"streamsBefore", connected.at("streams")},
      {"inputsIdleBefore", connected.at("inputsIdle")},
      {"frameBeforeAudio", connected.at("frameSent")},
      {"frameAfterVideo", sending.at("frameSent")},
      {"closeWindows", deletes},
      {"unpairs", unpairs},
      {"closeApps", closes},
      {"oldApplistXmlStatus", old_catalog_status},
      {"oldServerinfoXmlStatus", old_discovery_status},
      {"clientsAfter", media.clients().size()},
      {"streamsAfter", after.at("streams")},
      {"inputsIdleAfter", after.at("inputsIdle")},
      {"appIdAfter", after.at("appId")},
      {"available", lease.available()},
    };
    RecordProperty("j1Evidence", evidence.dump());
  }

  /** @brief Drive real mTLS pairing and targeted revocation through the instance's pinned adapter. */
  TEST_F(DenbarPairingWindowWire, InstancePinsBeforeBasicAndRevokesOnlyItsDesktopClient) {
    using namespace denbar::instance;
    const auto port = net::map_port(confighttp::PORT_HTTPS);
    local_media_client_t wrong(test_loopback(std::string(64, '0'), config::sunshine.username, password, port));
    EXPECT_THROW((void) wrong.clients(), std::exception);
    std::ifstream input(config::nvhttp.cert);
    const std::string pem {std::istreambuf_iterator<char>(input), {}};
    local_media_client_t media(test_loopback(::fingerprint(pem), config::sunshine.username, password, port));
    ASSERT_TRUE(media.clients().empty());
    const auto idle = media.observe();
    EXPECT_EQ(idle.at("idle"), true);
    EXPECT_EQ(idle.at("desktop"), true);
    EXPECT_EQ(idle.at("game"), true);
    EXPECT_EQ(idle.at("streams"), 0);
    EXPECT_EQ(idle.at("connected"), false);
    EXPECT_EQ(idle.at("appId"), "0");
    EXPECT_EQ(idle.at("pairingIdle"), true);
    EXPECT_FALSE(idle.contains("certificateSha256"));
    const auto id = new_id();
    auto cleanup = util::fail_guard([&] {
      nvhttp::close_pairing_window(id);
    });
    const auto pin = "0" + crypto::rand_alphabet(3, "0123456789");
    const auto reply = media.open(id, "127.0.0.1", pin, "desktop", [] {
      return 30;
    });
    ASSERT_EQ(reply.status, 201);
    ASSERT_EQ(reply.body.at("status"), "waiting");
    EXPECT_EQ(media.observe().at("pairingIdle"), false);
    ASSERT_NO_FATAL_FAILURE(exchange(pin, true, true));
    const auto paired = media.window(id);
    ASSERT_EQ(paired.status, 200);
    ASSERT_EQ(paired.body.at("status"), "paired");
    const auto uuid = paired.body.at("clientUuid").get<std::string>();
    const auto clients = media.clients();
    ASSERT_EQ(clients.size(), 1u);
    EXPECT_EQ(clients.at(0).at("name"), id);
    EXPECT_EQ(clients.at(0).at("uuid"), uuid);
    EXPECT_EQ(clients.at(0).at("certificateSha256"), ::fingerprint(box.x509));
    EXPECT_EQ(clients.at(0).at("entryType"), "desktop");
    EXPECT_EQ(clients.at(0).at("enabled"), true);
    EXPECT_FALSE(clients.at(0).contains("directDesktopOrigin"));
    EXPECT_EQ(media.close(id).status, 200);
    EXPECT_EQ(media.close(id).status, 404);
    ASSERT_EQ(media.clients().size(), 1u);
    EXPECT_EQ(box_request("/applist").get<int>("<xmlattr>.status_code"), 401);
    // A media restart between DELETE and durable unpair must preserve the UUID only for reconciliation.
    nvhttp::test_support::reset_client_state();
    nvhttp::test_support::reload_client_state();
    const auto retained = media.clients();
    ASSERT_EQ(retained.size(), 1u);
    EXPECT_EQ(retained.front().at("uuid"), uuid);
    EXPECT_EQ(retained.front().at("enabled"), false);
    EXPECT_FALSE(nvhttp::set_client_enabled(uuid, true));
    EXPECT_EQ(box_request("/applist").get<int>("<xmlattr>.status_code"), 401);
    ASSERT_TRUE(media.unpair(uuid));
    EXPECT_TRUE(media.clients().empty());
    const auto cleared = media.observe();
    EXPECT_EQ(cleared.at("generation"), idle.at("generation"));
    EXPECT_EQ(cleared.at("persistent"), true);
    EXPECT_EQ(cleared.at("pairingIdle"), true);
    nvhttp::test_support::reset_client_state();
    nvhttp::test_support::reload_client_state();
    SimpleWeb::Client<SimpleWeb::HTTPS> reconnect(destination(nvhttp::PORT_HTTPS), true, (directory / "box.pem").string(), (directory / "box-key.pem").string(), config::nvhttp.cert);
    reconnect.config.timeout = 5;
    const auto rejected = parse_root(reconnect.request("GET", "/applist")->content.string());
    EXPECT_EQ(rejected.get<int>("<xmlattr>.status_code"), 401);
  }
#endif

  /** @brief The instance endpoint requires authentication and rejects ambiguous or external state as durable. */
  TEST_F(DenbarPairingWindowWire, InstanceStateCannotAttestChangedOrTemporaryTrust) {
    const auto endpoint = "/api/denbar/instance-state";
    EXPECT_TRUE(management->request("GET", endpoint)->status_code.starts_with("401"));
    const auto persistent = [&] {
      return json::parse(management->request("GET", endpoint, "", headers)->content.string()).at("persistent").get<bool>();
    };
    std::ofstream(config::nvhttp.file_state) << R"({"fixture":true})";
    EXPECT_TRUE(persistent());
#ifdef _WIN32
    {
      // A reader can allow writes but prevent the atomic replacement required to revoke a certificate.
      const auto reader = CreateFileW((directory / "state.json").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      ASSERT_NE(reader, INVALID_HANDLE_VALUE);
      const auto release = util::fail_guard([&] {
        CloseHandle(reader);
      });
      EXPECT_FALSE(persistent());
    }
    EXPECT_TRUE(persistent());
#endif
    config::sunshine.flags.set(config::flag::FRESH_STATE);
    EXPECT_FALSE(persistent());
    config::sunshine.flags.reset(config::flag::FRESH_STATE);
    std::ofstream(config::nvhttp.file_state) << "unreadable state";
    EXPECT_FALSE(persistent());
    std::ofstream(config::nvhttp.file_state) << R"({"root":{"named_devices":[{"name":"foreign"}]}})";
    EXPECT_FALSE(persistent());
  }

  /** @brief Reading the assigned entry must be const and never reap a process or invoke application cleanup. */
  TEST_F(DenbarPairingWindowWire, InstanceStateObservesSelectedEntryUntilExplicitClose) {
    const auto &catalog = std::as_const(proc::proc);
    EXPECT_EQ(catalog.selected_app_id(), 0);
    ASSERT_EQ(proc::proc.execute(7608024, std::make_shared<rtsp_stream::launch_session_t>()), 0);
    auto close = util::fail_guard([] {
      proc::proc.terminate();
    });
    for (int sample = 0; sample < 2; ++sample) {
      const auto reply = management->request("GET", "/api/denbar/instance-state", "", headers);
      ASSERT_EQ(reply->status_code, "200 OK");
      EXPECT_EQ(json::parse(reply->content.string()).at("appId"), "7608024");
      EXPECT_EQ(catalog.selected_app_id(), 7608024);
    }
    proc::proc.terminate();
    close.disable();
    EXPECT_EQ(catalog.selected_app_id(), 0);
  }

  /** @brief Replaying one ULID cannot renew a live window or import extra control-plane fields. */
  TEST_F(DenbarPairingWindowWire, ManagedReplayCannotExtendOrChangeDesktopWindow) {
    const std::string id = "01J00000000000000000000001";
    auto cleanup = util::fail_guard([&] {
      nvhttp::close_pairing_window(id);
    });
    json body {{"sessionId", id}, {"address", "127.0.0.1"}, {"pin", crypto::rand_alphabet(4, "0123456789")}, {"ttlSeconds", 1}, {"entryType", "desktop"}};
    auto extra = body;
    extra["attemptId"] = id;
    EXPECT_TRUE(management->request("POST", window_path, extra.dump(), headers)->status_code.starts_with("400"));
    ASSERT_TRUE(management->request("POST", window_path, body.dump(), headers)->status_code.starts_with("201"));
    body["ttlSeconds"] = 120;
    body["entryType"] = "game";
    EXPECT_TRUE(management->request("POST", window_path, body.dump(), headers)->status_code.starts_with("409"));
    nvhttp::expire_pair_sessions(std::chrono::steady_clock::now() + 2s);
    const auto reply = management->request("GET", std::string(window_path) + "?sessionId=" + id, "", headers);
    const auto state = json::parse(reply->content.string());
    EXPECT_EQ(state.at("entryType"), "desktop");
    EXPECT_EQ(state.at("status"), "expired");
    EXPECT_FALSE(nvhttp::test_support::window_holds_pin());
    EXPECT_TRUE(management->request("POST", window_path, body.dump(), headers)->status_code.starts_with("409"));
  }

  /** @brief The instance receives the new UUID after native proof and the original box can reconnect. */
  TEST_F(DenbarPairingWindowWire, ApprovedBoxGetsOneUuidAndReconnectsWithItsCertificate) {
    run_window(scenario_e::paired);
  }

  /** @brief A desktop lease can discover and resume the desktop and cannot select the game launcher. */
  TEST_F(DenbarPairingWindowWire, DesktopLeaseOnlySeesAndUsesTheDesktop) {
    ASSERT_TRUE(std::filesystem::remove(launcher));
    run_window(scenario_e::paired, true);
  }

  /** @brief A new, locally enrolled identity discovers only the desktop on independent TLS connections without a PIN. */
  TEST_F(DenbarPairingWindowWire, DirectDesktopFreshBoxConnectsAndReconnectsWithoutPairing) {
    ASSERT_TRUE(std::filesystem::remove(launcher));
    const auto digest = fingerprint(box.x509);
    const std::string apps_path = "/applist?uniqueid=new-box";
    EXPECT_EQ(box_request(apps_path).get<int>("<xmlattr>.status_code"), 401);
    const json grant {{"action", "grant"}, {"fingerprint", digest}, {"certificate", box.x509}};
    const auto granted = management->request("POST", direct_path, grant.dump(), headers);
    ASSERT_EQ(granted->status_code, "200 OK");
    const auto uuid = json::parse(granted->content.string()).at("clientUuid").get<std::string>();
    ASSERT_FALSE(uuid.empty());
    for (int connection = 0; connection < 2; ++connection) {
      const auto apps = box_request(apps_path);
      ASSERT_EQ(apps.get<int>("<xmlattr>.status_code"), 200);
      ASSERT_EQ(apps.count("App"), 1u);
      EXPECT_EQ(apps.get<std::string>("App.AppTitle"), "云桌面");
      EXPECT_EQ(apps.get<int>("App.ID"), 7608024);
      nvhttp::test_support::reset_client_state();
      nvhttp::test_support::reload_client_state();
    }
    const auto repeated = management->request("POST", direct_path, grant.dump(), headers);
    ASSERT_EQ(repeated->status_code, "200 OK");
    EXPECT_EQ(json::parse(repeated->content.string()).at("clientUuid"), uuid);
    const auto list = management->request("GET", "/api/clients/list", "", headers);
    const auto clients = json::parse(list->content.string()).at("named_certs");
    ASSERT_EQ(clients.size(), 1u);
    EXPECT_TRUE(boost::iequals(clients.at(0).at("certificateSha256").get<std::string>(), digest));
    EXPECT_EQ(clients.at(0).at("directDesktopOrigin"), "imported");
    {
      ASSERT_EQ(proc::proc.execute(7608024, std::make_shared<rtsp_stream::launch_session_t>()), 0);
      const auto stop = util::fail_guard([] {
        proc::proc.terminate();
      });
      const auto info = box_request("/serverinfo?uniqueid=new-box");
      EXPECT_EQ(info.get<int>("PairStatus"), 1);
      EXPECT_EQ(info.get<int>("currentgame"), 7608024);
      auto &gate = denbar::session_gate();
      const auto token = gate.begin_config_update();
      ASSERT_TRUE(token);
      const auto unlock = util::fail_guard([&] {
        gate.end_config_update(*token);
      });
      const std::string resume = "/resume?rikey=00000000000000000000000000000000&rikeyid=1&localAudioPlayMode=0&appid=";
      EXPECT_EQ(box_request(resume + "1811640719").get<int>("<xmlattr>.status_code"), 403);
      // The held gate stops after application authorization, before a real encoder is needed.
      EXPECT_EQ(box_request(resume + "7608024").get<int>("<xmlattr>.status_code"), 409);
    }
    const json revoke {{"action", "revoke"}, {"fingerprint", digest}};
    ASSERT_EQ(management->request("POST", direct_path, revoke.dump(), headers)->status_code, "200 OK");
    nvhttp::test_support::reset_client_state();
    nvhttp::test_support::reload_client_state();
    EXPECT_EQ(box_request(apps_path).get<int>("<xmlattr>.status_code"), 401);
    EXPECT_TRUE(nvhttp::get_all_clients().empty());
  }

  /** @brief Opt-in encrypted launch and resume with an actual desktop encoder and a fresh box identity. */
  TEST_F(DenbarPairingWindowWire, DirectDesktopLiveEncoderLaunchAndResume) {
    const auto *live = std::getenv("DENBAR_TEST_LIVE_DESKTOP_ENCODER");
    if (!live || std::string_view(live) != "1") {
      GTEST_SKIP() << "Requires an active desktop encoder and DENBAR_TEST_LIVE_DESKTOP_ENCODER=1";
    }
    const auto saved_video = config::video;
    const auto saved_audio = config::audio;
    const auto restore = util::fail_guard([&] {
      config::video = saved_video;
      config::audio = saved_audio;
    });
    config::video.dd.configuration_option = config::video_t::dd_t::config_option_e::disabled;
    config::audio.external_audio = true;
    config::audio.install_steam_drivers = false;
    const auto platform = platf::init();
    ASSERT_TRUE(platform);
    const json grant {{"action", "grant"}, {"fingerprint", fingerprint(box.x509)}, {"certificate", box.x509}};
    ASSERT_EQ(management->request("POST", direct_path, grant.dump(), headers)->status_code, "200 OK");
    const auto stop = util::fail_guard([&] {
      rtsp_stream::terminate_sessions_by_cert(box.x509);
      proc::proc.terminate();
    });
    const std::string args = "?uniqueid=new-box&appid=7608024&mode=1280x720x60&localAudioPlayMode=0&corever=1&rikey=";
    const auto url = std::format("rtspenc://127.0.0.1:{}", net::map_port(rtsp_stream::RTSP_SETUP_PORT));
    const auto launch = box_request("/launch" + args + util::hex_vec(crypto::rand(16), true) + "&rikeyid=1", "box", 90);
    ASSERT_EQ(launch.get<int>("<xmlattr>.status_code"), 200) << launch.get<std::string>("<xmlattr>.status_message", "");
    EXPECT_EQ(launch.get<int>("gamesession"), 1);
    EXPECT_EQ(launch.get<std::string>("sessionUrl0"), url);
    rtsp_stream::terminate_sessions_by_cert(box.x509);
    EXPECT_EQ(box_request("/serverinfo?uniqueid=new-box").get<int>("currentgame"), 7608024);
    const auto resume = box_request("/resume" + args + util::hex_vec(crypto::rand(16), true) + "&rikeyid=2", "box", 90);
    ASSERT_EQ(resume.get<int>("<xmlattr>.status_code"), 200) << resume.get<std::string>("<xmlattr>.status_message", "");
    EXPECT_EQ(resume.get<int>("resume"), 1);
    EXPECT_EQ(resume.get<std::string>("sessionUrl0"), url);
    const json revoke {{"action", "revoke"}, {"fingerprint", fingerprint(box.x509)}};
    ASSERT_EQ(management->request("POST", direct_path, revoke.dump(), headers)->status_code, "200 OK");
    EXPECT_EQ(denbar::session_gate().state(), denbar::admission_state_e::idle);
    EXPECT_EQ(box_request("/applist").get<int>("<xmlattr>.status_code"), 401);
  }

  /** @brief The fingerprint picks one enabled client even when two paired boxes have the same name. */
  TEST_F(DenbarPairingWindowWire, DirectDesktopExistingBoxRetainsItsPairingAndOtherBoxKeepsItsRole) {
    const auto uuid = nvhttp::test_support::add_client("RK3576", box.x509, true);
    ASSERT_FALSE(uuid.empty());
    const auto peer = crypto::gen_creds("second-rk3576", 2048);
    std::ofstream(directory / "peer.pem") << peer.x509;
    std::ofstream(directory / "peer-key.pem") << peer.pkey;
    const auto cleanup = util::fail_guard([&] {
      std::filesystem::remove(directory / "peer.pem");
      std::filesystem::remove(directory / "peer-key.pem");
    });
    ASSERT_FALSE(nvhttp::test_support::add_client("RK3576", peer.x509, true).empty());
    const auto digest = fingerprint(box.x509);
    json operation {{"action", "grant"}, {"fingerprint", digest}};
    const auto issued = management->request("POST", direct_path, operation.dump(), headers);
    ASSERT_EQ(issued->status_code, "200 OK");
    EXPECT_EQ(json::parse(issued->content.string()).at("clientUuid"), uuid);
    EXPECT_EQ(box_request("/applist").get<int>("App.ID"), 7608024);
    EXPECT_EQ(box_request("/applist", "peer").get<int>("App.ID"), 1811640719);
    const json grant_other {{"action", "grant"}, {"fingerprint", fingerprint(peer.x509)}};
    EXPECT_EQ(management->request("POST", direct_path, grant_other.dump(), headers)->status_code, "409 Conflict");
    EXPECT_EQ(nvhttp::get_all_clients().at(0).at("directDesktopOrigin"), "paired");
    nvhttp::test_support::reset_client_state();
    nvhttp::test_support::reload_client_state();
    EXPECT_EQ(box_request("/applist").get<int>("App.ID"), 7608024);
    operation["action"] = "revoke";
    ASSERT_EQ(management->request("POST", direct_path, operation.dump(), headers)->status_code, "200 OK");
    ASSERT_EQ(management->request("POST", direct_path, operation.dump(), headers)->status_code, "200 OK");
    nvhttp::test_support::reset_client_state();
    nvhttp::test_support::reload_client_state();
    EXPECT_EQ(box_request("/applist").get<int>("App.ID"), 1811640719);
    EXPECT_EQ(box_request("/applist", "peer").get<int>("App.ID"), 1811640719);
    const auto clients = nvhttp::get_all_clients();
    ASSERT_EQ(clients.size(), 2u);
    EXPECT_EQ(clients.at(0).at("uuid"), uuid);
    EXPECT_FALSE(clients.at(0).contains("entryType"));
  }

  /** @brief Malformed enrollment, missing admin credentials or CSRF cannot create client trust. */
  TEST_F(DenbarPairingWindowWire, DirectDesktopRejectsUnauthorizedAndMismatchedCertificateRequests) {
    const auto digest = fingerprint(box.x509);
    const json grant {{"action", "grant"}, {"fingerprint", digest}, {"certificate", box.x509}};
    auto missing = headers;
    missing.erase("Authorization");
    EXPECT_EQ(management->request("POST", direct_path, grant.dump(), missing)->status_code, "401 Unauthorized");
    missing = headers;
    missing.erase("X-CSRF-Token");
    EXPECT_EQ(management->request("POST", direct_path, grant.dump(), missing)->status_code, "400 Bad Request");
    missing = headers;
    missing.erase("Content-Type");
    EXPECT_EQ(management->request("POST", direct_path, grant.dump(), missing)->status_code, "400 Bad Request");
    EXPECT_EQ(management->request("POST", std::string(direct_path) + "?action=grant", grant.dump(), headers)->status_code, "400 Bad Request");
    EXPECT_EQ(management->request("POST", direct_path, std::string(16385, ' '), headers)->status_code, "400 Bad Request");
    EXPECT_EQ(management->request("POST", direct_path, R"({"action":"revoke","action":"grant"})", headers)->status_code, "400 Bad Request");
    const auto status = [&](const json &body) {
      return management->request("POST", direct_path, body.dump(), headers)->status_code;
    };
    EXPECT_EQ(status({{"action", "grant"}, {"fingerprint", digest}}), "404 Not Found");
    for (const auto &invalid : {
           json {{"action", "grant"}, {"fingerprint", "bad"}},
           json {{"action", "grant"}, {"fingerprint", std::string(64, 'g')}},
           json {{"action", "grant"}, {"fingerprint", digest}, {"certificate", "bad"}},
           json {{"action", "grant"}, {"fingerprint", digest}, {"certificate", ""}},
           json {{"action", "grant"}, {"fingerprint", 123}},
           json {{"action", "grant"}, {"fingerprint", digest}, {"entryType", "game"}},
           json {{"action", "grant"}, {"fingerprint", std::string(64, '0')}, {"certificate", box.x509}},
           json {{"action", "grant"}, {"fingerprint", digest}, {"certificate", box.x509 + box.pkey}},
           json {{"action", "revoke"}, {"fingerprint", digest}, {"certificate", box.x509}},
           json {{"action", "enable-all"}, {"fingerprint", digest}},
         }) {
      EXPECT_EQ(status(invalid), "400 Bad Request");
    }
    EXPECT_TRUE(nvhttp::get_all_clients().empty());
    EXPECT_EQ(box_request("/applist").get<int>("<xmlattr>.status_code"), 401);
  }

  /** @brief Direct enrollment cannot override an active managed window, disabled client or ambiguous trust. */
  TEST_F(DenbarPairingWindowWire, DirectDesktopRefusesConflictingWindowAndIneligibleIdentities) {
    const json grant {{"action", "grant"}, {"fingerprint", fingerprint(box.x509)}, {"certificate", box.x509}};
    const auto post = [&] {
      return management->request("POST", direct_path, grant.dump(), headers)->status_code;
    };
    const json open {{"sessionId", session_id}, {"address", "127.0.0.1"}, {"pin", "0123"}, {"ttlSeconds", 30}, {"entryType", "desktop"}};
    ASSERT_EQ(management->request("POST", window_path, open.dump(), headers)->status_code, "201 Created");
    EXPECT_EQ(post(), "409 Conflict");
    EXPECT_TRUE(nvhttp::get_all_clients().empty());
    ASSERT_TRUE(nvhttp::close_pairing_window(session_id));
    const auto uuid = nvhttp::test_support::add_client("disabled", box.x509, false);
    ASSERT_FALSE(uuid.empty());
    EXPECT_EQ(post(), "409 Conflict");
    EXPECT_EQ(box_request("/applist").get<int>("<xmlattr>.status_code"), 401);
    ASSERT_TRUE(nvhttp::set_client_enabled(uuid, true));
    ASSERT_TRUE(nvhttp::test_support::duplicate_client(uuid));
    EXPECT_EQ(post(), "409 Conflict");
  }

  /** @brief Failure to persist an imported client must never authorize that client, including in memory. */
  TEST_F(DenbarPairingWindowWire, DirectDesktopFailedImportDoesNotTrustBox) {
    ASSERT_TRUE(std::filesystem::create_directory(config::nvhttp.file_state));
    const json grant {{"action", "grant"}, {"fingerprint", fingerprint(box.x509)}, {"certificate", box.x509}};
    EXPECT_EQ(management->request("POST", direct_path, grant.dump(), headers)->status_code, "503 Service Unavailable");
    EXPECT_TRUE(nvhttp::get_all_clients().empty());
    EXPECT_EQ(box_request("/applist").get<int>("<xmlattr>.status_code"), 401);
  }

  /** @brief Enrollment preserves trust updates that a separate writer committed after host startup. */
  TEST_F(DenbarPairingWindowWire, DirectDesktopGrantDoesNotOverwriteExternallyChangedTrust) {
    const auto peer = crypto::gen_creds("externally-enrolled", 2048);
    const json other {{"name", "other"}, {"uuid", session_id}, {"cert", peer.x509}, {"enabled", true}};
    const json external {{"root", {{"uniqueid", http::unique_id}, {"named_devices", json::array({other})}}}};
    std::ofstream(config::nvhttp.file_state) << external;
    const json grant {{"action", "grant"}, {"fingerprint", fingerprint(box.x509)}, {"certificate", box.x509}};
    EXPECT_EQ(management->request("POST", direct_path, grant.dump(), headers)->status_code, "503 Service Unavailable");
    EXPECT_EQ(json::parse(std::ifstream(config::nvhttp.file_state)), external);
    EXPECT_EQ(box_request("/applist").get<int>("<xmlattr>.status_code"), 401);
  }

  /** @brief Revocation fails closed in memory and can be retried once persistent state is writable. */
  TEST_F(DenbarPairingWindowWire, DirectDesktopFailedRevokeCanBeRetriedByFingerprint) {
    const auto uuid = nvhttp::test_support::add_client("already paired", box.x509, true);
    ASSERT_FALSE(uuid.empty());
    json operation {{"action", "grant"}, {"fingerprint", fingerprint(box.x509)}};
    ASSERT_EQ(management->request("POST", direct_path, operation.dump(), headers)->status_code, "200 OK");
    operation["action"] = "revoke";
    const auto persisted = json::parse(std::ifstream(config::nvhttp.file_state));
    std::ofstream(config::nvhttp.file_state) << "damaged state";
    EXPECT_EQ(management->request("POST", direct_path, operation.dump(), headers)->status_code, "503 Service Unavailable");
    EXPECT_EQ(box_request("/applist").get<int>("<xmlattr>.status_code"), 401);
    std::ofstream(config::nvhttp.file_state) << persisted;
    EXPECT_EQ(management->request("POST", direct_path, operation.dump(), headers)->status_code, "200 OK");
    nvhttp::test_support::reset_client_state();
    nvhttp::test_support::reload_client_state();
    EXPECT_EQ(box_request("/applist").get<int>("App.ID"), 1811640719);
    ASSERT_EQ(nvhttp::get_all_clients().size(), 1u);
    EXPECT_EQ(nvhttp::get_all_clients().at(0).at("uuid"), uuid);
  }

  /** @brief A paired box receives the complete PNG when its body exceeds the first HTTP read. */
  TEST_F(DenbarPairingWindowWire, RegisteredArtworkIsReturnedByteForByte) {
    auto catalog = json::parse(std::ifstream(config::stream.file_apps));
    catalog["apps"][0]["image-path"] = box_image.string();
    std::ofstream(config::stream.file_apps) << catalog;
    ASSERT_FALSE(nvhttp::test_support::add_client("fixture-box", box.x509, true).empty());
    SimpleWeb::Client<SimpleWeb::HTTPS> client(destination(nvhttp::PORT_HTTPS), true, (directory / "box.pem").string(), (directory / "box-key.pem").string(), config::nvhttp.cert);
    client.config.timeout = 5;
    const auto apps = parse_root(client.request("GET", "/applist")->content.string());
    ASSERT_EQ(apps.get<int>("<xmlattr>.status_code"), 200);
    const auto artwork = client.request("GET", "/appasset?appid=" + apps.get<std::string>("App.ID"));
    ASSERT_EQ(artwork->status_code, "200 OK");
    std::ifstream image_input(box_image, std::ios::binary);
    const std::string expected_image {std::istreambuf_iterator<char>(image_input), {}};
    ASSERT_GT(expected_image.size(), 512u);
    EXPECT_EQ(artwork->content.string(), expected_image);
  }

  /** @brief Desktop admission works before launcher installation, and game admission observes later changes without a restart. */
  TEST_F(DenbarPairingWindowWire, LauncherCanBeInstalledAfterDesktopOnlyRollout) {
    const json open {{"sessionId", session_id}, {"address", "127.0.0.1"}, {"pin", "0123"}, {"ttlSeconds", 30}};
    const auto post = [&](const json &body) {
      return management->request("POST", window_path, body.dump(), headers);
    };
    ASSERT_TRUE(std::filesystem::remove(launcher));
    const auto missing = post(open);
    ASSERT_EQ(missing->status_code, "503 Service Unavailable");
    EXPECT_EQ(json::parse(missing->content.string()).at("error"), "game_launcher_unavailable");
    EXPECT_TRUE(nvhttp::pairing_window_status(session_id).empty());
    ASSERT_TRUE(std::filesystem::create_directory(launcher));
    EXPECT_EQ(post(open)->status_code, "503 Service Unavailable");
    ASSERT_TRUE(std::filesystem::remove(launcher));

    json desktop = open;
    desktop["entryType"] = "desktop";
    ASSERT_EQ(post(desktop)->status_code, "201 Created");
    EXPECT_EQ(post(open)->status_code, "409 Conflict");
    ASSERT_TRUE(nvhttp::close_pairing_window(session_id));
    ASSERT_TRUE(std::ofstream(launcher).good());
    const auto catalog = json::parse(std::ifstream(config::stream.file_apps));
    for (const auto &invalid : {std::string {"denbar-launcher.exe"}, '"' + (directory / "box.pem").generic_string() + '"', '"' + launcher.generic_string() + "\" --run-other"}) {
      auto edited = catalog;
      edited["apps"][0]["cmd"] = invalid;
      std::ofstream(config::stream.file_apps) << edited;
      EXPECT_EQ(post(open)->status_code, "503 Service Unavailable");
    }
    std::ofstream(config::stream.file_apps) << catalog;
    ASSERT_EQ(post(open)->status_code, "201 Created");
    EXPECT_EQ(nvhttp::pairing_window_status(session_id).at("entryType"), "game");
  }

  /** @brief A complete exchange using a different PIN leaves no trust and denies the box's certificate. */
  TEST_F(DenbarPairingWindowWire, WrongPinDoesNotCreateTrustOrAllowCertificateReconnect) {
    run_window(scenario_e::wrong_pin);
  }

  /** @brief A successful cryptographic exchange cannot grant trust when its state file is unwritable. */
  TEST_F(DenbarPairingWindowWire, UnwritableStateRejectsAnOtherwiseValidBox) {
    run_window(scenario_e::persistence_failure);
  }

  /** @brief A changed host identity during an open window must survive even a correct PIN exchange. */
  TEST_F(DenbarPairingWindowWire, InstancePairingDoesNotOverwriteAReplacedHostIdentity) {
    const auto pin = crypto::rand_alphabet(4, "0123456789");
    const json body {{"sessionId", session_id}, {"address", "127.0.0.1"}, {"pin", pin}, {"ttlSeconds", 30}, {"entryType", "desktop"}};
    ASSERT_EQ(management->request("POST", window_path, body.dump(), headers)->status_code, "201 Created");
    const json external {{"root", {{"uniqueid", uuid_util::uuid_t::generate().string()}}}};
    std::ofstream(config::nvhttp.file_state) << external;
    ASSERT_NO_FATAL_FAILURE(exchange(pin, true, false));
    EXPECT_EQ(nvhttp::pairing_window_status(session_id).at("status"), "failed");
    EXPECT_TRUE(nvhttp::get_all_clients().empty());
    EXPECT_TRUE(json::parse(std::ifstream(config::nvhttp.file_state)) == external);
  }

  /** @brief Explicitly revoking the UUID allows a different lease to open and denies the former certificate. */
  TEST_F(DenbarPairingWindowWire, RevokeByUuidAllowsTheNextLeaseToReplaceTheTerminalWindow) {
    run_window(scenario_e::revoke_and_replace);
  }

  /** @brief A host configured to discard state must decline a durable lease grant. */
  TEST_F(DenbarPairingWindowWire, FreshStateCannotOpenManagedWindow) {
    config::sunshine.flags.set(config::flag::FRESH_STATE);
    const json open {{"sessionId", session_id}, {"address", "127.0.0.1"}, {"pin", "0123"}, {"ttlSeconds", 30}};
    EXPECT_EQ(management->request("POST", window_path, open.dump(), headers)->status_code, "409 Conflict");
    EXPECT_TRUE(nvhttp::pairing_window_status(session_id).empty());
  }

  /** @brief A foreign trust update is never erased to make a targeted revocation appear successful. */
  TEST_F(DenbarPairingWindowWire, UnpairDoesNotOverwriteAnExternalClient) {
    const auto uuid = nvhttp::test_support::add_client("leased-box", box.x509, true);
    ASSERT_FALSE(uuid.empty());
    const auto external = R"({"root":{"uniqueid":"changed","named_devices":[{"name":"foreign"}]}})";
    std::ofstream(config::nvhttp.file_state) << external;
    const auto reply = management->request("POST", "/api/clients/unpair", json {{"uuid", uuid}}.dump(), headers);
    EXPECT_TRUE(reply->status_code.starts_with("503"));
    EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(box.x509));
    std::ifstream disk(config::nvhttp.file_state);
    EXPECT_EQ(json::parse(disk), json::parse(external));
  }

  /** @brief Revocation denies TLS and cancels pending RTSP immediately, and the same UUID can retry persistence. */
  TEST_F(DenbarPairingWindowWire, FailedRevocationCanRetryWithoutAuthorizingTheBox) {
    const auto uuid = nvhttp::test_support::add_client("fixture-box", box.x509, true);
    ASSERT_FALSE(uuid.empty());
    const auto persisted = [&] {
      std::ifstream state(config::nvhttp.file_state);
      return json::parse(state);
    }();
    ASSERT_EQ(persisted.at("root").at("named_devices").at(0).at("uuid"), uuid);
    std::ofstream(config::nvhttp.file_state) << "unreadable state";

    auto pending = std::make_shared<rtsp_stream::launch_session_t>();
    pending->id = 9187;
    pending->client_cert = box.x509;
    ASSERT_TRUE(rtsp_stream::launch_session_raise(pending));
    const auto clear = util::fail_guard([&] {
      rtsp_stream::launch_session_clear(pending->id);
    });
    const auto unpair = [&] {
      return management->request("POST", "/api/clients/unpair", json {{"uuid", uuid}}.dump(), headers);
    };
    const auto failed = unpair();
    EXPECT_EQ(failed->status_code, "503 Service Unavailable");
    EXPECT_FALSE(json::parse(failed->content.string()).at("status").get<bool>());
    EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(box.x509));
    EXPECT_TRUE(rtsp_stream::launch_session_raise(pending));
    const auto disabled = nvhttp::get_all_clients();
    ASSERT_EQ(disabled.size(), 1u);
    EXPECT_EQ(disabled.at(0).at("uuid"), uuid);
    EXPECT_EQ(disabled.at(0).at("enabled"), false);
    // An overlapping enable request must not resurrect an incompletely revoked UUID.
    EXPECT_FALSE(nvhttp::set_client_enabled(uuid, true));
    EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(box.x509));

    std::ofstream(config::nvhttp.file_state) << persisted;
#ifdef _WIN32
    {
      // Allow the normal read but retain the original file across a failed atomic replacement.
      const auto original = CreateFileW((directory / "state.json").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      ASSERT_NE(original, INVALID_HANDLE_VALUE);
      const auto unlock = util::fail_guard([&] {
        CloseHandle(original);
      });
      const auto locked = unpair();
      EXPECT_EQ(locked->status_code, "503 Service Unavailable");
      EXPECT_FALSE(json::parse(locked->content.string()).at("status").get<bool>());
      std::ifstream state(config::nvhttp.file_state);
      EXPECT_EQ(json::parse(state), persisted);
    }
#endif
    const auto retried = unpair();
    EXPECT_EQ(retried->status_code, "200 OK");
    EXPECT_TRUE(json::parse(retried->content.string()).at("status").get<bool>());
    nvhttp::test_support::reset_client_state();
    nvhttp::test_support::reload_client_state();
    EXPECT_TRUE(nvhttp::get_all_clients().empty());
    EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(box.x509));
  }

  /** @brief Concurrent credential rotation and client revocation must preserve both commits in the shared JSON file. */
  TEST_F(DenbarPairingWindowWire, RotatingManagementCredentialsCannotRestoreARevokedClient) {
    const auto &path = config::nvhttp.file_state;
    std::ofstream(path) << json {{"retained", std::string(64 * 1024, 'x')}};
    for (int iteration = 0; iteration < 8; ++iteration) {
      const auto uuid = nvhttp::test_support::add_client("fixture-box", box.x509, true);
      ASSERT_FALSE(uuid.empty());
      const auto username = std::format("controller-{}", iteration);
      std::barrier ready {2};
      int rotation_result = -1;
      std::jthread rotate([&] {
        ready.arrive_and_wait();
        rotation_result = http::save_user_creds(path, username, "rotated-password");
      });
      ready.arrive_and_wait();
      const auto revoked = nvhttp::unpair_client(uuid);
      rotate.join();
      ASSERT_TRUE(revoked);
      ASSERT_EQ(rotation_result, 0);
      std::ifstream state(path);
      ASSERT_EQ(json::parse(state).at("username"), username);
      nvhttp::test_support::reset_client_state();
      nvhttp::test_support::reload_client_state();
      ASSERT_TRUE(nvhttp::get_all_clients().empty());
    }
  }
}  // namespace

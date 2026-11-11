/**
 * @file tests/unit/test_denbar_rtsp.cpp
 * @brief Exercise actual ANNOUNCE policy rejection through a loopback RTSP socket.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <chrono>
#include <string>
#include <thread>

// lib includes
#include <boost/asio.hpp>
extern "C" {
#include <moonlight-common-c/src/Rtsp.h>
}

// local includes
#include "src/config.h"
#include "src/input.h"
#include "src/rtsp.h"
#include "src/stream.h"
#include "src/video.h"

namespace rtsp_stream {
  class rtsp_server_t;
  extern rtsp_server_t server;  ///< Production pending queue exercised by admission failure tests.
  /**
   * @brief Release the actual RTSP parser allocation.
   * @param message Owned message.
   */
  void free_msg(PRTSP_MESSAGE message);
  using msg_t = util::safe_ptr<RTSP_MESSAGE, &free_msg>;  ///< Production dispatcher ownership.
  /**
   * @brief Invoke the production ANNOUNCE handler.
   * @param sock Connected server socket.
   * @param session Admitted launch snapshot.
   * @param req Parsed request.
   */
  void cmd_announce(rtsp_server_t *, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);
}  // namespace rtsp_stream

/**
 * @brief Real socket fixture with mandatory encryption stopping accepted media before resource allocation.
 */
class DenbarRtsp: public BaseTest {
protected:
  denbar::admission_gate &gate = denbar::session_gate();  ///< Process-lifetime authority outlives canceled timer callbacks.
  std::shared_ptr<rtsp_stream::launch_session_t> launch = std::make_shared<rtsp_stream::launch_session_t>();  ///< Fixture-owned handshake.
  rtsp_stream::launch_session_t &session = *launch;  ///< Shared pending generation.
  int previous_encryption {};  ///< Restore upstream policy.
  int previous_hevc {};  ///< Restore capability advertisement.

  /** @brief Seed an actual reservation and immutable HEVC profile. */
  void SetUp() override {
    BaseTest::SetUp();
    previous_encryption = config::stream.lan_encryption_mode;
    previous_hevc = video::active_hevc_mode;
    config::stream.lan_encryption_mode = config::ENCRYPTION_MODE_MANDATORY;
    video::active_hevc_mode = 2;
    auto profile = std::make_shared<denbar::profile_t>();
    profile->allow_experimental = true;
    profile->allowed_modes.push_back({"hevc", 1920, 1080, 60, 20000, "Experimental", ""});
    session.profile = profile;
    const auto token = gate.reserve("paired-client");
    ASSERT_TRUE(token);
    session.admission = std::make_shared<denbar::admission_lease>(gate, *token);
    session.id = static_cast<uint32_t>(session.admission->token());
    session.iv.resize(16);
    session.gcm_key.resize(16);
  }

  /** @brief Restore process configuration and release fixture-owned admission. */
  void TearDown() override {
    stream::session::set_start_failure_hook({});
    rtsp_stream::terminate_sessions();
    if (session.admission) {
      session.admission->release();
    }
    session.admission.reset();
    config::stream.lan_encryption_mode = previous_encryption;
    video::active_hevc_mode = previous_hevc;
    BaseTest::TearDown();
  }

  /**
   * @brief Send a fully parsed real request and read its server response.
   * @param maximum Raw maximum bitrate.
   * @param configured Raw configured bitrate.
   * @param extra Additional SDP attributes for malformed/duplicate tests.
   * @param actual_server Whether to use the real pending/session queue.
   * @param edit Optional edit of a mandatory field without adding duplicate attributes.
   * @return Complete response text.
   */
  std::string announce(std::string maximum = "16000", std::string configured = "20000", std::string extra = "", bool actual_server = false, std::function<void(std::string &)> edit = {}) {
    using boost::asio::ip::tcp;
    boost::asio::io_context io;
    tcp::acceptor acceptor(io, {boost::asio::ip::address_v4::loopback(), 0});
    tcp::socket client(io);
    client.connect(acceptor.local_endpoint());
    auto socket = acceptor.accept();
    auto body = std::string("v=0\r\ns=DenbarTest\r\na=x-nv-audio.surround.numChannels:2\r\na=x-nv-audio.surround.channelMask:3\r\na=x-nv-audio.surround.AudioQuality:1\r\na=x-nv-video[0].packetSize:1392\r\na=x-nv-video[0].clientViewportHt:1080\r\na=x-nv-video[0].clientViewportWd:1920\r\na=x-nv-video[0].maxFPS:60\r\na=x-nv-vqos[0].bw.maximumBitrateKbps:") + maximum + "\r\na=x-nv-video[0].videoEncoderSlicesPerFrame:1\r\na=x-nv-video[0].maxNumReferenceFrames:1\r\na=x-nv-vqos[0].bitStreamFormat:1\r\na=x-ml-video.configuredBitrateKbps:" + configured + "\r\n" + extra;
    if (edit) {
      edit(body);
    }
    auto wire = "ANNOUNCE rtsp://127.0.0.1:48010 RTSP/1.0\r\nCSeq: 42\r\nHost: 127.0.0.1\r\nContent-Type: application/sdp\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    rtsp_stream::msg_t request {new RTSP_MESSAGE {}};
    EXPECT_EQ(parseRtspMessage(request.get(), wire.data(), wire.size()), 0);
    rtsp_stream::cmd_announce(actual_server ? &rtsp_stream::server : nullptr, socket, session, std::move(request));
    socket.shutdown(tcp::socket::shutdown_send);
    std::string response;
    boost::system::error_code error;
    boost::asio::read(client, boost::asio::dynamic_buffer(response), error);
    EXPECT_EQ(error, boost::asio::error::eof);
    return response;
  }
};

TEST_F(DenbarRtsp, ValidMoonlightBudgetReachesEncryptionCheckAndReleasesFailedHandshake) {
  EXPECT_TRUE(announce().starts_with("RTSP/1.0 403"));
  EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
}

TEST_F(DenbarRtsp, Enabled4K300FpsModeReachesEncryptionCheck) {
  auto profile = std::make_shared<denbar::profile_t>(*session.profile);
  profile->allowed_modes.front().width = 3840;
  profile->allowed_modes.front().height = 2160;
  profile->allowed_modes.front().fps = 300;
  session.profile = profile;
  EXPECT_TRUE(announce("16000", "20000", "", false, [](auto &body) {
                body.replace(body.find("clientViewportWd:1920"), sizeof("clientViewportWd:1920") - 1, "clientViewportWd:3840");
                body.replace(body.find("clientViewportHt:1080"), sizeof("clientViewportHt:1080") - 1, "clientViewportHt:2160");
                const auto position = body.find("maxFPS:60");
                body.replace(position, std::string("maxFPS:60").size(), "maxFPS:300");
              }).starts_with("RTSP/1.0 403"));
  EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
}

TEST_F(DenbarRtsp, OversizedMaximumCannotHideBehindSmallConfiguredBudget) {
  EXPECT_TRUE(announce("100000", "1000").starts_with("RTSP/1.0 400"));
  EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
}

TEST_F(DenbarRtsp, ConfiguredBudgetIsValidatedBeforeFecDeductions) {
  EXPECT_TRUE(announce("16000", "24000").starts_with("RTSP/1.0 400"));
  EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
}

TEST_F(DenbarRtsp, DuplicateMediaFieldIsRejectedBeforeAllocation) {
  EXPECT_TRUE(announce("16000", "20000", "a=x-nv-video[0].maxFPS:240\r\n").starts_with("RTSP/1.0 400"));
}

TEST_F(DenbarRtsp, MalformedBudgetIsNotParsedAsAValidNumericPrefix) {
  EXPECT_TRUE(announce("16000junk", "20000").starts_with("RTSP/1.0 400"));
}

TEST_F(DenbarRtsp, PacketAndAudioSizesCannotBypassTheValidatedMediaTuple) {
  EXPECT_TRUE(announce("16000", "20000", "", false, [](auto &body) {
                const auto position = body.find("packetSize:1392");
                body.replace(position, std::string("packetSize:1392").size(), "packetSize:0");
              }).starts_with("RTSP/1.0 400"));
  session.admission = std::make_shared<denbar::admission_lease>(gate, *gate.reserve("retry"));
  EXPECT_TRUE(announce("16000", "20000", "a=x-nv-aqos.packetDuration:2147483647\r\n").starts_with("RTSP/1.0 400"));
}

TEST_F(DenbarRtsp, RejectedRepeatedAnnounceNeverReleasesAnActiveTransport) {
  ASSERT_TRUE(session.admission->activate());
  EXPECT_TRUE(announce("100000", "1000").starts_with("RTSP/1.0 400"));
  EXPECT_EQ(gate.state(), denbar::admission_state_e::active);
}

TEST_F(DenbarRtsp, ActivatedStartFailureClearsTheRealPendingQueueBeforeRetry) {
  config::stream.lan_encryption_mode = config::ENCRYPTION_MODE_NEVER;
  unsigned observed = 0;
  stream::session::set_start_failure_hook([&](unsigned stage) {
    observed = stage;
    throw std::runtime_error("injected startup failure");
  });
  ASSERT_TRUE(rtsp_stream::launch_session_raise(launch));
  EXPECT_TRUE(announce("16000", "20000", "", true).starts_with("RTSP/1.0 500"));
  EXPECT_EQ(observed, 1u);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
  const auto token = gate.reserve("retry");
  ASSERT_TRUE(token);
  auto next = std::make_shared<rtsp_stream::launch_session_t>();
  next->id = session.id + 1;
  next->admission = std::make_shared<denbar::admission_lease>(gate, *token);
  EXPECT_TRUE(rtsp_stream::launch_session_raise(next));
  rtsp_stream::launch_session_clear(next->id);
}

TEST_F(DenbarRtsp, ActualTimerExpiryAllowsRetryAndCanceledCallbacksCannotExpireTheNewOwner) {
  const auto previous_timeout = config::stream.ping_timeout;
  auto restore = util::fail_guard([&] {
    config::stream.ping_timeout = previous_timeout;
  });
  config::stream.ping_timeout = std::chrono::seconds(0);
  ASSERT_TRUE(rtsp_stream::launch_session_raise(launch));
  // Windows may enqueue the timer completion after the first nonblocking poll.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  do {
    rtsp_stream::poll_pending_callbacks();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while (gate.state() != denbar::admission_state_e::idle && std::chrono::steady_clock::now() < deadline);
  ASSERT_EQ(gate.state(), denbar::admission_state_e::idle);

  const auto retry = gate.reserve("expired-retry");
  ASSERT_TRUE(retry);
  session.admission = std::make_shared<denbar::admission_lease>(gate, *retry);
  ++session.id;
  ASSERT_TRUE(rtsp_stream::launch_session_raise(launch));
  rtsp_stream::launch_session_clear(session.id);
  const auto next = gate.reserve("new-owner");
  ASSERT_TRUE(next);
  session.admission = std::make_shared<denbar::admission_lease>(gate, *next);
  ++session.id;
  config::stream.ping_timeout = std::chrono::seconds(60);
  ASSERT_TRUE(rtsp_stream::launch_session_raise(launch));
  rtsp_stream::poll_pending_callbacks();
  EXPECT_TRUE(session.admission->is_reserved());
}

TEST_F(DenbarRtsp, TargetedRevocationClearsOnlyItsOwnPendingTransport) {
  session.client_cert = "client-a-certificate";
  ASSERT_TRUE(rtsp_stream::launch_session_raise(launch));
  rtsp_stream::terminate_sessions_by_cert("client-b-certificate");
  EXPECT_TRUE(session.admission->is_reserved());
  rtsp_stream::terminate_sessions_by_cert(session.client_cert);
  EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
  session.admission = std::make_shared<denbar::admission_lease>(gate, *gate.reserve("retry"));
  ++session.id;
  EXPECT_TRUE(rtsp_stream::launch_session_raise(launch));
}

TEST_F(DenbarRtsp, PartialWorkersAndPortConflictReleaseActualResourcesBeforeRetry) {
  const auto old_port = config::sunshine.port;
  auto restore = util::fail_guard([&] {
    config::sunshine.port = old_port;
  });
  config::sunshine.port = 57989;
  config::stream.lan_encryption_mode = config::ENCRYPTION_MODE_NEVER;
  auto input_context = input::init();
  unsigned observed = 0;
  unsigned fail_at = 3;
  stream::session::set_start_failure_hook([&](unsigned stage) {
    observed = stage;
    if (stage == fail_at) {
      throw std::runtime_error("partial worker failure");
    }
  });
  const auto attempt = [&] {
    ASSERT_TRUE(rtsp_stream::launch_session_raise(launch));
    const auto before = std::chrono::steady_clock::now();
    EXPECT_TRUE(announce("16000", "20000", "", true).starts_with("RTSP/1.0 500"));
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(5));
    EXPECT_EQ(gate.state(), denbar::admission_state_e::idle);
    session.admission = std::make_shared<denbar::admission_lease>(gate, *gate.reserve("retry"));
    ++session.id;
  };
  boost::asio::io_context io;
  boost::asio::ip::udp::socket occupied(io, {boost::asio::ip::address_v4::any(), 57998});
  attempt();
  EXPECT_EQ(observed, 1u);
  occupied.close();
  fail_at = 2;
  attempt();
  EXPECT_EQ(observed, 2u);
  fail_at = 3;
  attempt();
  EXPECT_EQ(observed, 3u);
}

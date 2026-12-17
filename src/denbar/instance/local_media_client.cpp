/**
 * @file src/denbar/instance/local_media_client.cpp
 * @brief Pinned management TLS and exact request bodies for lease-scoped operations.
 */
// local includes
#include "local_media_client.h"

// standard includes
#include <array>
#include <format>

// lib includes
#include <Simple-Web-Server/client_https.hpp>
#include <Simple-Web-Server/crypto.hpp>

namespace denbar::instance {
  namespace {
    constexpr auto path = "/api/denbar/pairing-window";  ///< Lease-scoped window path.

    /** @brief A TLS handshake must establish the provisioned DER digest before sending any headers. */
    class pinned_client_t: public SimpleWeb::Client<SimpleWeb::HTTPS> {
    public:
      /** @brief Restrict all exchanges to the numeric loopback and a provisioned leaf. */
      pinned_client_t(const std::string &pin, unsigned short port):
          Client(std::format("127.0.0.1:{}", port)) {
        config.timeout_connect = 2;
        config.timeout = 2;
        config.max_response_streambuf_size = 65536;
        context.set_verify_callback([pin](bool, boost::asio::ssl::verify_context &ctx) {
          auto *store = ctx.native_handle();
          if (X509_STORE_CTX_get_error_depth(store) != 0) {
            return true;
          }
          auto *leaf = X509_STORE_CTX_get_current_cert(store);
          std::array<unsigned char, 32> bytes {};
          unsigned int length {};
          if (!leaf || X509_digest(leaf, EVP_sha256(), bytes.data(), &length) != 1 || length != bytes.size()) {
            return false;
          }
          std::string actual;
          for (const auto byte : bytes) {
            actual += std::format("{:02X}", byte);
          }
          return actual == pin && X509_cmp_current_time(X509_get0_notBefore(leaf)) < 0 && X509_cmp_current_time(X509_get0_notAfter(leaf)) > 0;
        });
      }

    private:
      /** @brief Disable Simple-Web-Server's implicit replay on a short response header or write failure. */
      void connect(const std::shared_ptr<Session> &session) override {
        session->connection->attempt_reconnect = false;
        Client::connect(session);
      }
    };

    /** @brief Bind Basic authorization to the pinned local listener only. */
    request_t transport(std::string pin, const std::string &username, const std::string &password, unsigned short port) {
      pin = fingerprint(std::move(pin));
      if (pin.empty() || username.empty() || username.contains(':') || password.empty()) {
        throw std::invalid_argument("missing local identity");
      }
      const auto basic = "Basic " + SimpleWeb::Crypto::Base64::encode(username + ":" + password);
      return [pin, basic, port](const std::string &method, const std::string &target, const json &body, const std::string &token) {
        pinned_client_t connection(pin, port);
        SimpleWeb::CaseInsensitiveMultimap headers {{"Authorization", basic}, {"Content-Type", "application/json"}, {"Connection", "close"}};
        if (!token.empty()) {
          headers.emplace("X-CSRF-Token", token);
        }
        const auto response = connection.request(method, target, body.is_null() ? "" : body.dump(), headers);
        const auto status = std::stoi(response->status_code);
        const auto text = response->content.string();
        // A generic HTTP 404 or a proxy error cannot establish the absence of trust.
        return reply_t {status, text.empty() ? json() : decode(text)};
      };
    }

    /** @brief Reject ambiguous application status even on HTTP success. */
    bool successful(const reply_t &reply) {
      return reply.status == 200 && reply.body.is_object() && reply.body.contains("status") && reply.body.at("status") == true;
    }
  }  // namespace

  request_t loopback(std::string pin, const std::string &username, const std::string &password) {
    return transport(std::move(pin), username, password, 47990);
  }

#ifdef SUNSHINE_TESTS
  request_t test_loopback(std::string pin, const std::string &username, const std::string &password, unsigned short port) {
    return transport(std::move(pin), username, password, port);
  }
#endif

  local_media_client_t::local_media_client_t(request_t request):
      request_(std::move(request)) {}

  std::string local_media_client_t::csrf() const {
    const auto reply = request_("GET", "/api/csrf-token", nullptr, "");
    const auto token = reply.body.at("csrf_token").get<std::string>();
    if (reply.status != 200 || token.empty() || token.find_first_of("\r\n") != token.npos || token.contains('\0')) {
      throw std::runtime_error("media authentication failed");
    }
    return token;
  }

  json local_media_client_t::observe() const {
    auto reply = request_("GET", "/api/denbar/instance-state", nullptr, "");
    if (!successful(reply)) {
      throw std::runtime_error("unknown media state");
    }
    return reply.body;
  }

  json local_media_client_t::clients() const {
    auto reply = request_("GET", "/api/clients/list", nullptr, "");
    if (!successful(reply) || !reply.body.at("named_certs").is_array()) {
      throw std::runtime_error("unknown media trust");
    }
    return reply.body.at("named_certs");
  }

  reply_t local_media_client_t::window(const std::string &session) const {
    if (!ulid(session)) {
      throw std::invalid_argument("invalid lease identifier");
    }
    return request_("GET", std::string(path) + "?sessionId=" + session, nullptr, "");
  }

  reply_t local_media_client_t::open(const std::string &session, const std::string &address, const std::string &pin, const std::string &role, const std::function<int()> &commit_ttl) const {
    if (!ulid(session) || !unicast(address) || pin.size() != 4 || pin.find_first_not_of("0123456789") != pin.npos || (role != "desktop" && role != "game")) {
      throw std::invalid_argument("invalid managed window");
    }
    const auto token = csrf();
    const auto ttl = commit_ttl();
    if (ttl < 1 || ttl > 120) {
      throw std::invalid_argument("invalid window lifetime");
    }
    return request_("POST", path, {{"sessionId", session}, {"address", address}, {"pin", pin}, {"ttlSeconds", ttl}, {"entryType", role}}, token);
  }

  reply_t local_media_client_t::close(const std::string &session) const {
    if (!ulid(session)) {
      throw std::invalid_argument("invalid lease identifier");
    }
    return request_("DELETE", path, {{"sessionId", session}}, csrf());
  }

  bool local_media_client_t::unpair(const std::string &uuid) const {
    if (uuid.empty()) {
      throw std::invalid_argument("missing client identity");
    }
    return successful(request_("POST", "/api/clients/unpair", {{"uuid", uuid}}, csrf()));
  }

  bool local_media_client_t::close_app() const {
    return successful(request_("POST", "/api/apps/close", nullptr, csrf()));
  }
}  // namespace denbar::instance

/**
 * @file src/nvhttp.cpp
 * @brief Definitions for the nvhttp (GameStream) server.
 */
// macros
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <istream>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

// lib includes
#include <boost/algorithm/string/predicate.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/context_base.hpp>
#include <boost/asio/streambuf.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include "config.h"
#include "denbar/host.h"
#include "denbar/listener.h"
#include "denbar/media_observation.h"
#include "denbar/profile_store.h"
#include "denbar/protocol.h"
#include "denbar/ulid.h"
#include "display_device.h"
#include "file_handler.h"
#include "globals.h"
#include "httpcommon.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"
#include "platform/common.h"
#include "process.h"
#include "rtsp.h"
#include "string_hash.h"
#include "system_tray.h"
#include "utility.h"
#include "uuid.h"
#include "video.h"

#ifdef _WIN32
  // lib includes
  #include <windows.h>
#endif

using namespace std::literals;

namespace nvhttp {

  static constexpr std::string_view EMPTY_PROPERTY_TREE_ERROR_MSG = "Property tree is empty. Probably, control flow got interrupted by an unexpected C++ exception. This is a bug in Sunshine. Moonlight-qt will report Malformed XML (missing root element)."sv;

  namespace fs = std::filesystem;
  namespace pt = boost::property_tree;

  crypto::cert_chain_t cert_chain;  ///< Enabled paired-client certificates accepted by Sunshine's GameStream HTTPS server.

  /**
   * @brief Get the mutex protecting paired-client authorization state.
   *
   * @return Mutex serializing paired-client state and certificate authorization changes.
   */
  std::mutex &client_auth_mutex() {
    static std::mutex mutex;
    return mutex;
  }

  /** @brief Certificate identity bound to a particular TLS request, never a client-supplied header. */
  struct request_identity_t {
    std::string certificate;  ///< Canonical certificate proven by this TLS connection.
    std::string name;  ///< Current paired-client display name.
    std::optional<pairing_entry_e> entry;  ///< Trusted lease entry, or no restriction field for legacy certificates.
  };

  using identity_request_t = SimpleWeb::ServerBase<SunshineHTTPS>::Request;  ///< HTTPS request ownership key.
  std::mutex request_identity_mutex;  ///< Protects weak request associations, independently of client authorization.
  std::map<std::weak_ptr<identity_request_t>, std::string, std::owner_less<std::weak_ptr<identity_request_t>>> request_certificates;  ///< Expired requests are pruned; no connection is kept alive.
  /**
   * @brief Revalidate the certificate associated with this request against current paired-client state.
   * @param request Actual request registered at TLS handshake completion.
   * @return Current trusted identity, or no value after revocation or absent association.
   */
  std::optional<request_identity_t> request_identity(const std::shared_ptr<identity_request_t> &request);

  /**
   * @brief HTTPS server backend that adds Sunshine's client-certificate verification.
   */
  class SunshineHTTPSServer: public SimpleWeb::ServerBase<SunshineHTTPS> {
  public:
    /**
     * @brief Initialize the HTTPS server with Sunshine's certificate and key files.
     *
     * @param certification_file Path to the server certificate file.
     * @param private_key_file Path to the matching private key file.
     */
    SunshineHTTPSServer(const std::string &certification_file, const std::string &private_key_file):
        ServerBase<SunshineHTTPS>::ServerBase(443) {
      // Disabling TLS 1.0 and 1.1 (see RFC 8996)
      context.set_options(boost::asio::ssl::context::no_tlsv1);
      context.set_options(boost::asio::ssl::context::no_tlsv1_1);
      context.use_certificate_chain_file(certification_file);
      context.use_private_key_file(private_key_file, boost::asio::ssl::context::pem);
    }

    std::function<int(SSL *)> verify;  ///< Callback that validates a client's TLS certificate after handshake.
    std::function<void(std::shared_ptr<Response>, std::shared_ptr<Request>)> on_verify_failed;  ///< Handler used to return the pairing challenge when client verification fails.

  protected:
    boost::asio::ssl::context context {boost::asio::ssl::context::tls_server};  ///< TLS server context configured with Sunshine's certificate and protocol policy.

    /**
     * @brief Enable client-certificate verification after the listening socket is bound.
     * @details Ignore the TLS preverification result and context so failed authorization can receive an HTTP error.
     */
    void after_bind() override {
      if (verify) {
        context.set_verify_mode(boost::asio::ssl::verify_peer | boost::asio::ssl::verify_fail_if_no_peer_cert | boost::asio::ssl::verify_client_once);
        context.set_verify_callback([](int, boost::asio::ssl::verify_context &) {
          // To respond with an error message, a connection must be established
          return 1;
        });
      }
    }

    /**
     * @brief Bind a certificate rejection to a known, read-only probe without routing its request.
     * @details The TLS decision is final. Read one bounded header under a deadline into a separate
     *          buffer. Never attach an identity, parse a body or echo query parameters.
     * @param session Rejected TLS connection, closed after a single denial.
     */
    void reject_client(const std::shared_ptr<Session> &session) {
      auto header = std::make_shared<boost::asio::streambuf>(16384);
      session->connection->set_timeout(5);
      boost::asio::async_read_until(*session->connection->socket, *header, "\r\n\r\n", [this, session, header](const SimpleWeb::error_code &ec, std::size_t) {
        session->connection->cancel_timeout();
        auto guard = session->connection->handler_runner->continue_lock();
        if (!guard || ec) {
          session->connection->close();
          return;
        }

        std::istream input(header.get());
        std::string line;
        std::getline(input, line);
        constexpr auto get = "GET "sv;
        constexpr auto http11 = " HTTP/1.1\r"sv;
        constexpr auto http10 = " HTTP/1.0\r"sv;
        if (line.size() > get.size() + http11.size() && line.starts_with(get) && (line.ends_with(http11) || line.ends_with(http10))) {
          const auto target = std::string_view(line).substr(get.size(), line.size() - get.size() - http11.size());
          const auto path = target.substr(0, target.find('?'));
          if (target.find_first_of(" \t\r\n"sv) == std::string_view::npos && (path == "/serverinfo"sv || path == "/applist"sv)) {
            session->request->path = path;
          }
        }
        this->write(session, on_verify_failed);
      });
    }

    /**
     * @brief Process a completed TLS handshake under the callback's server lifetime guard.
     *
     * @param session Session whose TLS handshake has completed.
     * @param ec Result of the asynchronous handshake.
     * @pre The caller holds the session's handler scope guard.
     */
    void handle_handshake(const std::shared_ptr<Session> &session, const SimpleWeb::error_code &ec) {
      if (!ec) {
        if (verify && !verify(session->connection->socket->native_handle())) {
          reject_client(session);
        } else {
          crypto::x509_t certificate {SSL_get1_peer_certificate(session->connection->socket->native_handle())};
          if (certificate) {
            std::lock_guard lock(request_identity_mutex);
            std::erase_if(request_certificates, [](const auto &entry) {
              return entry.first.expired();
            });
            request_certificates[session->request] = crypto::pem(certificate);
          }
          this->read(session);
        }
      } else if (this->on_error) {
        this->on_error(session->request, ec);
      }
    }

    // This is Server<HTTPS>::accept() with SSL validation support added
    /**
     * @brief Accept a pending connection and arm the server for the next client.
     * @details Keep each handler's scope guard alive until all access to the server has finished.
     */
    void accept() override {
      auto connection = create_connection(*io_service, context);

      acceptor->async_accept(connection->socket->lowest_layer(), [this, connection](const SimpleWeb::error_code &ec) {
        if (auto lock = connection->handler_runner->continue_lock(); lock) {
          if (ec != SimpleWeb::error::operation_aborted) {
            this->accept();
          }

          auto session = std::make_shared<Session>(config.max_request_streambuf_size, connection);

          if (!ec) {
            boost::asio::ip::tcp::no_delay option(true);
            SimpleWeb::error_code option_error;
            session->connection->socket->lowest_layer().set_option(option, option_error);

            session->connection->set_timeout(config.timeout_request);
            session->connection->socket->async_handshake(boost::asio::ssl::stream_base::server, [this, session](const SimpleWeb::error_code &ec) {
              session->connection->cancel_timeout();
              if (auto lock = session->connection->handler_runner->continue_lock(); lock) {
                this->handle_handshake(session, ec);
              }
            });
          } else if (this->on_error) {
            this->on_error(session->request, ec);
          }
        }
      });
    }
  };

  /**
   * @brief HTTPS server type used for GameStream endpoints requiring TLS.
   */
  using https_server_t = SunshineHTTPSServer;
  /**
   * @brief Plain HTTP server type used for GameStream endpoints without TLS.
   */
  using http_server_t = SimpleWeb::Server<SimpleWeb::HTTP>;

  /**
   * @brief Internal HTTPS credential paths for the configuration server.
   */
  struct conf_intern_t {
    std::string servercert;  ///< Server certificate PEM string.
    std::string pkey;  ///< Private key PEM string or path.
  };

  conf_intern_t conf_intern;  ///< TLS credential paths loaded from Sunshine's runtime configuration.

  /**
   * @brief Certificate entry associated with a client name and UUID.
   */
  struct named_cert_t {
    std::string name;  ///< Human-readable name for this item.
    std::string uuid;  ///< Persistent Moonlight client UUID associated with the certificate.
    std::string cert;  ///< Certificate PEM string or path.
    bool enabled = true;  ///< Whether this persisted client entry may connect.
    std::optional<std::string> entry_type;  ///< Persisted entry token, absent for manual pairings. Malformed values block authorization.
    std::optional<std::string> direct_origin;  ///< Local grant provenance: "paired" restores legacy trust, "imported" removes newly provisioned trust.
    bool revoke_pending = false;  ///< Retain a frozen UUID for targeted removal without permitting reactivation.
  };

  /**
   * @brief Return the persisted access policy token for a trusted lease.
   * @param entry Entry approved by the instance service.
   * @return Canonical on-disk and management API token.
   */
  std::string_view entry_name(pairing_entry_e entry) {
    return entry == pairing_entry_e::desktop ? "desktop"sv : "game"sv;
  }

  /**
   * @brief Check that a paired record either predates role restrictions or holds an explicitly supported role.
   * @param record Persisted client entry.
   * @return True for the legacy representation or a recognized explicit token.
   */
  bool valid_client_entry(const named_cert_t &record) {
    if (record.direct_origin) {
      return record.entry_type == "desktop" && (*record.direct_origin == "paired" || *record.direct_origin == "imported");
    }
    return !record.entry_type || *record.entry_type == "game" || *record.entry_type == "desktop";
  }

  /**
   * @brief Distinguish host-named Java leases from manual, direct and legacy pairings.
   * @param record A media trust record whose role, if present, was assigned by the host.
   * @return True only for role-scoped Java sessions with no direct access grant.
   */
  bool instance_client(const named_cert_t &record) {
    return record.entry_type && !record.direct_origin && denbar::is_ulid(record.name);
  }

  /**
   * @brief Persisted pairing data for one Moonlight client.
   */
  struct client_t {
    std::vector<named_cert_t> named_devices;  ///< Persisted Moonlight clients allowed to pair or reconnect.
  };

  // uniqueID, session
  std::unordered_map<std::string, pair_session_t, util::transparent_string_hash, std::equal_to<>> map_id_sess;  ///< Pairing sessions keyed by temporary unique ID.

  /** @brief Lease-owned one-time approval, guarded by the pairing-session mutex. */
  struct pairing_window_t {
    std::string session_id;  ///< Trusted identifier supplied by the instance service.
    std::string address;  ///< Expected canonical numeric peer address.
    std::string pin;  ///< Wiped on consumption, expiry or close.
    std::chrono::system_clock::time_point opened;  ///< Earliest accepted HTTP header timestamp.
    std::chrono::steady_clock::time_point deadline;  ///< Latest time at which trust can be granted.
    std::string_view status = "waiting";  ///< Waiting, pairing or a terminal result.
    std::string candidate;  ///< Unique ID of the sole handshake that consumed the PIN.
    std::string client_uuid;  ///< Persistent identity returned by the successful trust grant.
    pairing_entry_e entry = pairing_entry_e::game;  ///< Role approved before the first pairing request.

    /** @brief Remove the PIN bytes before releasing their storage. */
    void clear_pin() {
      OPENSSL_cleanse(pin.data(), pin.size());
      pin.clear();
    }
  };

  std::optional<pairing_window_t> pairing_window;  ///< At most one instance lease may authorize pairing.

  /**
   * @brief Get the mutex protecting pairing-session state.
   *
   * @return Mutex serializing pairing-session storage and lifecycle transitions.
   */
  std::mutex &map_id_sess_mutex() {
    static std::mutex mutex;
    return mutex;
  }

  client_t client_root;  ///< In-memory representation of the paired-client database.
  pt::ptree persisted_client_root;  ///< Last observed on-disk trust subtree, excluding separately managed Web credentials. Guarded by client_auth_mutex().
  std::atomic<uint32_t> session_id_counter;  ///< Monotonic counter used to allocate GameStream session IDs.

  // Set by TLS verify callback, read by launch/resume handler (single-threaded HTTPS server)

  /**
   * @brief Case-insensitive map used for HTTP headers and query parameters.
   */
  using args_t = SimpleWeb::CaseInsensitiveMultimap;
  /**
   * @brief Shared HTTPS response object passed to GameStream handlers.
   */
  using resp_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Response>;
  /**
   * @brief Shared HTTPS request object received by GameStream handlers.
   */
  using req_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Request>;
  /**
   * @brief Shared HTTP response object passed to redirect and discovery handlers.
   */
  using resp_http_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Response>;
  /**
   * @brief Shared HTTP request object received by redirect and discovery handlers.
   */
  using req_http_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Request>;

  /**
   * @brief Certificate operations supported by the pairing API.
   */
  enum class op_e {
    ADD,  ///< Add certificate
    REMOVE  ///< Remove certificate
  };

  /**
   * @brief Read a named query argument from the HTTP request map.
   *
   * @param args Parsed query-string argument map.
   * @param name Query parameter name to read.
   * @param default_value Value returned when the parameter is absent.
   * @return Query parameter value, default value, or an empty string.
   */
  std::string get_arg(const args_t &args, const char *name, const char *default_value = nullptr) {
    auto it = args.find(name);
    if (it == std::end(args)) {
      if (default_value != nullptr) {
        return std::string(default_value);
      }

      throw std::out_of_range(name);
    }
    return it->second;
  }

  /**
   * @brief Atomically publish a trust change without truncating the existing credentials.
   * @param path Destination inside the protected service configuration.
   * @param exists Whether state was present when read.
   * @param root State document with its unrelated top-level fields preserved.
   * @param deadline Monotonic grant deadline checked after flushing the staged bytes, or the maximum time for revocation.
   * @return True after replacing the destination.
   */
  bool commit_client_state(const fs::path &path, bool exists, const pt::ptree &root, std::chrono::steady_clock::time_point deadline) {
    auto staged = path;
    staged += ".pairing-" + uuid_util::uuid_t::generate().string();
    auto cleanup = util::fail_guard([&] {
      std::error_code ignored;
      fs::remove(staged, ignored);
    });
    std::ostringstream bytes;
    pt::write_json(bytes, root);
    if (!denbar::write_profile_file(staged, std::move(bytes).str()) || std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
#ifdef _WIN32
    // ReplaceFile preserves the existing state's access-control list and other file attributes.
    return exists ? ReplaceFileW(path.c_str(), staged.c_str(), nullptr, 0, nullptr, nullptr) :
                    MoveFileExW(staged.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH);
#else
    std::error_code error;
    if (exists) {
      const auto permissions = fs::status(path, error).permissions();
      if (error) {
        return false;
      }
      fs::permissions(staged, permissions, error);
      if (error) {
        return false;
      }
      fs::rename(staged, path, error);
    } else {
      fs::create_hard_link(staged, path, error);
    }
    return !error;
#endif
  }

  /**
   * @brief Compare parsed trust documents across JSON formatting differences.
   * @param previous Last observed trust subtree.
   * @param current Trust subtree read immediately before committing the operation.
   * @return Whether scalar values, ordered arrays and unique object fields match.
   */
  bool same_client_state(const pt::ptree &previous, const pt::ptree &current) {
    if (previous.data() != current.data() || previous.size() != current.size()) {
      return false;
    }
    if (previous.empty()) {
      return true;
    }
    if (previous.front().first.empty()) {
      auto right = current.begin();
      for (const auto &[key, value] : previous) {
        if (!key.empty() || !right->first.empty() || !same_client_state(value, right->second)) {
          return false;
        }
        ++right;
      }
      return true;
    }
    for (const auto &[key, value] : previous) {
      if (key.empty() || previous.count(key) != 1 || current.count(key) != 1 || !same_client_state(value, current.find(key)->second)) {
        return false;
      }
    }
    return true;
  }

  /**
   * @brief Persist the current state to its backing store.
   * @param grant_deadline When set, atomically publish a new managed trust record before this deadline.
   * @param revoked_uuid When set, atomically remove this identity while retaining other clients and credentials.
   * @param replacement Atomically persist this proposed set of clients before publishing it to TLS.
   * @return True when the trust document was saved.
   */
  bool save_state(std::optional<std::chrono::steady_clock::time_point> grant_deadline = std::nullopt, std::optional<std::string_view> revoked_uuid = std::nullopt, const client_t *replacement = nullptr) {
    std::lock_guard file_lock {http::state_file_mutex()};
    pt::ptree root;

    std::error_code ec;
    const auto exists = fs::exists(config::nvhttp.file_state, ec);
    if (ec) {
      return false;
    }
    if (exists) {
      try {
        pt::read_json(config::nvhttp.file_state, root);
      } catch (std::exception &e) {
        BOOST_LOG(error) << "Couldn't read "sv << config::nvhttp.file_state << ": "sv << e.what();
        return false;
      }
    }

    if (grant_deadline) {
      // An incompletely persisted revocation or external state change must not be overwritten by new trust.
      for (const auto key : {"root.named_devices", "root.devices"}) {
        if (const auto existing = root.get_child_optional(key); existing && (!existing->empty() || !existing->data().empty())) {
          return false;
        }
      }
    }

    const pt::ptree empty_root;
    if ((grant_deadline || replacement || revoked_uuid) && (root.count("root") > 1 || !same_client_state(persisted_client_root, std::as_const(root).get_child("root", empty_root)))) {
      // Refuse to replace identities written by a different instance or administrator since our last read.
      return false;
    }
    if (auto existing_root = root.get_child_optional("root")) {
      existing_root->erase("devices");
      existing_root->erase("named_devices");
    }

    root.put("root.uniqueid", http::unique_id);
    const auto &client = replacement ? *replacement : client_root;

    pt::ptree named_cert_nodes;
    for (auto &named_cert : client.named_devices) {
      if (revoked_uuid && named_cert.uuid == *revoked_uuid) {
        continue;
      }
      pt::ptree named_cert_node;
      named_cert_node.put("name"s, named_cert.name);
      named_cert_node.put("cert"s, named_cert.cert);
      named_cert_node.put("uuid"s, named_cert.uuid);
      named_cert_node.put("enabled"s, named_cert.enabled && !named_cert.revoke_pending);
      if (named_cert.entry_type) {
        named_cert_node.put("entryType", *named_cert.entry_type);
      }
      if (named_cert.direct_origin) {
        named_cert_node.put("directDesktopOrigin", *named_cert.direct_origin);
      }
      named_cert_nodes.push_back(std::make_pair(""s, named_cert_node));
    }
    root.add_child("root.named_devices"s, named_cert_nodes);

    try {
      if (grant_deadline || revoked_uuid || replacement) {
        if (!commit_client_state(config::nvhttp.file_state, exists, root, grant_deadline.value_or(std::chrono::steady_clock::time_point::max()))) {
          return false;
        }
      } else {
        pt::write_json(config::nvhttp.file_state, root);
      }
      persisted_client_root = root.get_child("root");
    } catch (std::exception &e) {
      BOOST_LOG(error) << "Couldn't write "sv << config::nvhttp.file_state << ": "sv << e.what();
      return false;
    }
    return true;
  }

  /**
   * @brief Convert a PEM certificate to Sunshine's canonical OpenSSL serialization.
   *
   * @param cert_pem PEM-encoded certificate to canonicalize.
   * @return Canonical PEM text, or an empty string when the certificate is invalid.
   */
  std::string canonical_certificate_pem(const std::string_view cert_pem) {
    auto certificate = crypto::x509(cert_pem);
    return certificate ? crypto::pem(certificate) : std::string {};
  }

  /**
   * @brief Rebuild the GameStream trust stores from enabled paired-client records.
   *
   * @note The caller must hold `client_auth_mutex()`.
   */
  void rebuild_client_cert_chain() {
    cert_chain.clear();
    for (const auto &named_cert : client_root.named_devices) {
      if (!named_cert.enabled || named_cert.revoke_pending) {
        continue;
      }

      auto certificate = crypto::x509(named_cert.cert);
      if (!certificate) {
        BOOST_LOG(warning) << "Ignoring invalid paired-client certificate"sv;
        continue;
      }

      cert_chain.add(std::move(certificate));
    }
  }

  /**
   * @brief Check whether a certificate exactly matches an enabled paired-client record.
   *
   * @param certificate Parsed client certificate to compare by canonical X.509 identity.
   * @return `true` only when exactly one matching paired-client record is enabled.
   * @note The caller must hold `client_auth_mutex()`.
   */
  bool is_client_enabled(const X509 *certificate) {
    bool matched = false;
    for (const auto &named_cert : client_root.named_devices) {
      if (auto stored_certificate = crypto::x509(named_cert.cert); !stored_certificate || X509_cmp(stored_certificate.get(), certificate) != 0) {
        continue;
      }

      if (matched || !named_cert.enabled || named_cert.revoke_pending) {
        return false;
      }
      matched = true;
    }
    return matched;
  }

  /**
   * @brief Verify a client certificate against the exact enabled paired identity.
   *
   * @param certificate Parsed client certificate presented during the TLS handshake.
   * @return `nullptr` when authorized, otherwise a non-sensitive error string.
   * @note The caller must hold `client_auth_mutex()`.
   */
  const char *verify_client_certificate(X509 *certificate) {
    if (const auto verification_error = cert_chain.verify(certificate); verification_error) {
      return verification_error;
    }
    return is_client_enabled(certificate) ? nullptr : "Client certificate identity is not enabled";
  }

  /**
   * @brief Load state from its backing store.
   */
  void load_state() {
    std::lock_guard auth_lock {client_auth_mutex()};
    std::lock_guard file_lock {http::state_file_mutex()};
    if (!fs::exists(config::nvhttp.file_state)) {
      BOOST_LOG(info) << "File "sv << config::nvhttp.file_state << " doesn't exist"sv;
      persisted_client_root.clear();
      http::unique_id = uuid_util::uuid_t::generate().string();
      return;
    }

    pt::ptree tree;
    try {
      pt::read_json(config::nvhttp.file_state, tree);
    } catch (std::exception &e) {
      BOOST_LOG(error) << "Couldn't read "sv << config::nvhttp.file_state << ": "sv << e.what();

      return;
    }

    auto unique_id_p = tree.get_optional<std::string>("root.uniqueid");
    if (!unique_id_p) {
      // This file doesn't contain moonlight credentials
      persisted_client_root.clear();
      http::unique_id = uuid_util::uuid_t::generate().string();
      return;
    }
    http::unique_id = std::move(*unique_id_p);

    auto root = tree.get_child("root");
    client_t client;

    // Import from old format
    if (root.get_child_optional("devices")) {
      auto device_nodes = root.get_child("devices");
      for (auto &[_, device_node] : device_nodes) {
        auto uniqID = device_node.get<std::string>("uniqueid");

        if (device_node.count("certs")) {
          for (auto &[_, el] : device_node.get_child("certs")) {
            named_cert_t named_cert;
            named_cert.name = ""s;
            named_cert.cert = el.get_value<std::string>();
            named_cert.uuid = uuid_util::uuid_t::generate().string();
            client.named_devices.emplace_back(named_cert);
          }
        }
      }
    }

    if (root.count("named_devices")) {
      for (auto &[_, el] : root.get_child("named_devices")) {
        named_cert_t named_cert;
        named_cert.name = el.get_child("name").get_value<std::string>();
        named_cert.cert = el.get_child("cert").get_value<std::string>();
        named_cert.uuid = el.get_child("uuid").get_value<std::string>();
        named_cert.enabled = el.get<bool>("enabled", true);
        if (const auto policy = el.get_child_optional("entryType")) {
          named_cert.entry_type = el.count("entryType") == 1 && policy->empty() ? policy->data() : std::string {};
        }
        if (const auto origin = el.get_child_optional("directDesktopOrigin")) {
          named_cert.direct_origin = el.count("directDesktopOrigin") == 1 && origin->empty() ? origin->data() : std::string {};
        }
        if (!valid_client_entry(named_cert)) {
          named_cert.enabled = false;
        }
        // A new media process cannot inherit the old process's live window or grant.
        // Keep the original UUID in the list so the controller can finish durable removal.
        named_cert.revoke_pending = instance_client(named_cert);
        client.named_devices.emplace_back(named_cert);
      }
    }

    for (auto &named_cert : client.named_devices) {
      auto canonical_certificate = canonical_certificate_pem(named_cert.cert);
      if (!canonical_certificate.empty()) {
        named_cert.cert = std::move(canonical_certificate);
      }
    }

    client_root = std::move(client);
    persisted_client_root = std::move(root);
    rebuild_client_cert_chain();
  }

  /**
   * @brief Add authorized client data.
   *
   * A completed pairing replaces all records with the same exact X.509 identity so legacy duplicate records cannot make the newly paired client fail authorization.
   *
   * @param name Human-readable name to assign.
   * @param cert Certificate data or object used by the operation.
   * @param exclusive_deadline Managed lease deadline, requiring an empty trust list at authorization.
   * @param entry Trusted lease policy to bind to the certificate, or no policy for manual pairing.
   * @return Persistent UUID for the added client, or an empty string when the certificate is invalid.
   */
  std::string add_authorized_client(const std::string &name, std::string &&cert, std::optional<std::chrono::steady_clock::time_point> exclusive_deadline = std::nullopt, std::optional<pairing_entry_e> entry = std::nullopt) {
    auto certificate = crypto::x509(cert);
    if (!certificate) {
      return {};
    }

    named_cert_t named_cert;
    named_cert.name = name;
    named_cert.cert = crypto::pem(certificate);
    named_cert.uuid = uuid_util::uuid_t::generate().string();
    if (entry) {
      named_cert.entry_type = entry_name(*entry);
    }
    const auto uuid = named_cert.uuid;

    std::lock_guard lock {client_auth_mutex()};
    if (exclusive_deadline && (!client_root.named_devices.empty() || std::chrono::steady_clock::now() >= *exclusive_deadline)) {
      return {};
    }
    if (std::ranges::any_of(client_root.named_devices, [&](const named_cert_t &stored) {
          return stored.direct_origin && stored.cert == named_cert.cert;
        })) {
      // An ordinary PIN handshake cannot replace a local administrator's direct grant with a legacy role.
      return {};
    }
    std::erase_if(client_root.named_devices, [&certificate](const named_cert_t &existing_client) {
      auto existing_certificate = crypto::x509(existing_client.cert);
      return existing_certificate && X509_cmp(existing_certificate.get(), certificate.get()) == 0;
    });
    client_root.named_devices.emplace_back(std::move(named_cert));
    if (!config::sunshine.flags[config::flag::FRESH_STATE] && !save_state(exclusive_deadline) && exclusive_deadline) {
      // Managed grants require an empty trust list and remain behind the certificate mutex through this commit.
      client_root.named_devices.clear();
      return {};
    }
    rebuild_client_cert_chain();
    return uuid;
  }

  /**
   * @brief Create launch session.
   *
   * @param host_audio Host audio.
   * @param args Arguments forwarded to the callable or parser.
   * @param identity Certificate identity bound to the authenticated TLS request.
   * @return Constructed launch session object.
   */
  std::shared_ptr<rtsp_stream::launch_session_t> make_launch_session(bool host_audio, const args_t &args, const request_identity_t &identity) {
    auto launch_session = std::make_shared<rtsp_stream::launch_session_t>();

    launch_session->id = ++session_id_counter;

    auto rikey = util::from_hex_vec(get_arg(args, "rikey"), true);
    std::copy(rikey.cbegin(), rikey.cend(), std::back_inserter(launch_session->gcm_key));

    launch_session->host_audio = host_audio;
    auto mode = std::stringstream(get_arg(args, "mode", "0x0x0"));
    // Split mode by the char "x", to populate width/height/fps
    int x = 0;
    std::string segment;
    while (std::getline(mode, segment, 'x')) {
      if (x == 0) {
        launch_session->width = atoi(segment.c_str());
      }
      if (x == 1) {
        launch_session->height = atoi(segment.c_str());
      }
      if (x == 2) {
        launch_session->fps = atoi(segment.c_str());
      }
      x++;
    }
    launch_session->unique_id = (get_arg(args, "uniqueid", "unknown"));
    launch_session->appid = (int) util::from_view(get_arg(args, "appid", "unknown"));
    launch_session->enable_sops = util::from_view(get_arg(args, "sops", "0"));
    launch_session->surround_info = (int) util::from_view(get_arg(args, "surroundAudioInfo", "196610"));
    launch_session->surround_params = (get_arg(args, "surroundParams", ""));
    launch_session->continuous_audio = util::from_view(get_arg(args, "continuousAudio", "0"));
    launch_session->gcmap = (int) util::from_view(get_arg(args, "gcmap", "0"));
    launch_session->enable_hdr = util::from_view(get_arg(args, "hdrMode", "0"));

    // Encrypted RTSP is enabled with client reported corever >= 1
    auto corever = util::from_view(get_arg(args, "corever", "0"));
    if (corever >= 1) {
      launch_session->rtsp_cipher = crypto::cipher::gcm_t {
        launch_session->gcm_key,
        false
      };
      launch_session->rtsp_iv_counter = 0;
    }
    launch_session->rtsp_url_scheme = launch_session->rtsp_cipher ? "rtspenc://"s : "rtsp://"s;
    launch_session->client_cert = identity.certificate;
    launch_session->client_name = identity.name;

    // Generate the unique identifiers for this connection that we will send later during RTSP handshake
    std::array<unsigned char, 8> raw_payload;
    RAND_bytes(raw_payload.data(), raw_payload.size());
    launch_session->av_ping_payload = util::hex_vec(raw_payload);
    RAND_bytes((unsigned char *) &launch_session->control_connect_data, sizeof(launch_session->control_connect_data));

    launch_session->iv.resize(16);
    uint32_t prepend_iv = util::endian::big<uint32_t>((int) util::from_view(get_arg(args, "rikeyid")));
    auto prepend_iv_p = (uint8_t *) &prepend_iv;
    std::copy(prepend_iv_p, prepend_iv_p + sizeof(prepend_iv), std::begin(launch_session->iv));
    return launch_session;
  }

  /**
   * @brief Write a finite GameStream reply with a byte length before closing its connection.
   * @param response HTTP or HTTPS response retained until the reply is ready to send.
   * @param body Complete text or seekable binary stream.
   * @param status HTTP response status.
   * @param headers Additional response headers.
   */
  template<class Response, class Body>
  void write_game_response(const Response &response, Body &&body, SimpleWeb::StatusCode status = SimpleWeb::StatusCode::success_ok, SimpleWeb::CaseInsensitiveMultimap headers = {}) {
    // Simple-Web-Server calculates Content-Length only while the close flag is clear.
    headers.emplace("Connection", "close");
    response->write(status, std::forward<Body>(body), headers);
    response->close_connection_after_response = true;
  }

  /**
   * @brief Serialize one GameStream XML reply using the same framing for HTTP and HTTPS.
   * @param response HTTP or HTTPS response to complete.
   * @param tree GameStream XML document.
   */
  template<class Response>
  void write_game_xml(const Response &response, const pt::ptree &tree) {
    std::ostringstream data;
    pt::write_xml(data, tree);
    write_game_response(response, std::move(data).str());
  }

  /**
   * @brief Send the GameStream certificate rejection and close this connection.
   * @param response One-shot HTTPS response.
   * @param request Request identified by its path, without the query string.
   */
  void write_certificate_denial(resp_https_t response, req_https_t request) {
    pt::ptree tree;
    tree.put("root.<xmlattr>.status_code"s, 401);
    tree.put("root.<xmlattr>.query"s, request->path);
    tree.put("root.<xmlattr>.status_message"s, "The client is not authorized. Certificate verification failed."s);
    write_game_xml(response, tree);
  }

  /**
   * @brief Write a completed response to the client waiting for PIN approval.
   *
   * @param sess Pairing session that owns the waiting response.
   * @param tree XML response body to write.
   * @return `true` when a live response was available.
   */
  bool write_pairing_response(pair_session_t &sess, const pt::ptree &tree) {
    auto &response = sess.async_insert_pin.response;
    if (response.has_left() && response.left()) {
      write_game_xml(response.left(), tree);
    } else if (response.has_right() && response.right()) {
      write_game_xml(response.right(), tree);
    } else {
      return false;
    }

    response = std::monostate {};
    return true;
  }

  /**
   * @brief Publish the final result of a pairing handshake.
   *
   * @param sess Pairing session whose waiter should be notified.
   * @param success Whether the client completed the authenticated handshake.
   */
  void complete_pairing(pair_session_t &sess, const bool success) {
    {
      std::lock_guard lock {sess.completion->mutex};
      if (sess.completion->result.has_value()) {
        return;
      }
      sess.completion->result = success;
    }
    sess.completion->condition.notify_all();
  }

  /**
   * @brief Expire stale pairing sessions while the session mutex is held.
   *
   * @param now Monotonic time used to evaluate session deadlines.
   */
  void expire_pair_sessions_unlocked(const std::chrono::steady_clock::time_point now) {
    if (pairing_window && (pairing_window->status == "waiting" || pairing_window->status == "pairing") && now >= pairing_window->deadline) {
      pairing_window->clear_pin();
      pairing_window->status = "expired";
    }
    for (auto it = map_id_sess.begin(); it != map_id_sess.end();) {
      if (it->second.async_insert_pin.expires_at > now) {
        ++it;
        continue;
      }

      pt::ptree tree;
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 408);
      tree.put("root.<xmlattr>.status_message", "Pairing session expired");
      write_pairing_response(it->second, tree);
      complete_pairing(it->second, false);
      it = map_id_sess.erase(it);
    }
  }

  /**
   * @brief Insert a manual pairing after resolving pending windows and expiring stale entries under the registry lock.
   * @param sess Incoming manual handshake.
   * @param pairing_id Receives the generated operator approval identifier.
   * @return Insertion result.
   */
  pair_session_insert_e insert_pair_session_unlocked(pair_session_t sess, std::string &pairing_id) {
    pairing_id.clear();

    if (map_id_sess.contains(sess.client.uniqueID)) {
      return pair_session_insert_e::ALREADY_EXISTS;
    }
    if (map_id_sess.size() >= MAX_PENDING_PAIRING_SESSIONS) {
      return pair_session_insert_e::FULL;
    }

    do {
      pairing_id = crypto::rand_alphabet(PAIRING_ID_SIZE, "0123456789abcdef"sv);
    } while (std::ranges::any_of(map_id_sess, [&](const auto &entry) {
      return entry.second.async_insert_pin.id == pairing_id;
    }));

    sess.async_insert_pin.id = pairing_id;
    sess.async_insert_pin.expires_at = std::chrono::steady_clock::now() + PAIRING_SESSION_TIMEOUT;
    map_id_sess.try_emplace(sess.client.uniqueID, std::move(sess));
    return pair_session_insert_e::ADDED;
  }

  pair_session_insert_e insert_pair_session(pair_session_t sess, std::string &pairing_id) {
    std::scoped_lock lock {map_id_sess_mutex()};
    expire_pair_sessions_unlocked(std::chrono::steady_clock::now());
    if (pairing_window) {
      pairing_id.clear();
      return pair_session_insert_e::FULL;
    }
    return insert_pair_session_unlocked(std::move(sess), pairing_id);
  }

  /**
   * @brief Remove a previously approved but abandoned manual handshake while holding the registry mutex.
   * @param unique_id Client-supplied handshake identifier.
   * @return True when the next request may replace the old handshake.
   */
  bool evict_abandoned_pair_session_unlocked(const std::string &unique_id) {
    const auto sess_it = map_id_sess.find(unique_id);
    if (sess_it == map_id_sess.end() || sess_it->second.last_phase == PAIR_PHASE::NONE) {
      return false;
    }

    complete_pairing(sess_it->second, false);
    map_id_sess.erase(sess_it);
    return true;
  }

  bool evict_abandoned_pair_session(const std::string &unique_id) {
    std::scoped_lock lock {map_id_sess_mutex()};
    return !pairing_window && evict_abandoned_pair_session_unlocked(unique_id);
  }

  bool is_valid_pairing_id(const std::string_view pairing_id) {
    return pairing_id.size() == PAIRING_ID_SIZE && std::ranges::all_of(pairing_id, [](const char character) {
             return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') || (character >= 'A' && character <= 'F');
           });
  }

  bool is_valid_pairing_pin(const std::string_view pin) {
    return pin.size() == 4 && std::ranges::all_of(pin, [](const char character) {
             return character >= '0' && character <= '9';
           });
  }

  /**
   * @brief Access the current lease's deadline thread while holding the pairing mutex.
   *
   * @return The thread responsible for expiring the current invitation.
   */
  std::jthread &window_timer() {
    static std::jthread worker;
    return worker;
  }

  /**
   * @brief Wait for one deadline with synchronization owned by this thread until it exits.
   * @param stop Cancellation requested by a lease replacement, explicit close or service shutdown.
   * @param deadline Monotonic expiration time.
   */
  void await_window_expiration(std::stop_token stop, std::chrono::steady_clock::time_point deadline) {
    std::mutex mutex;
    std::condition_variable_any wake;
    std::unique_lock lock {mutex};
    wake.wait_until(lock, stop, deadline, [] {
      return false;
    });
    if (!stop.stop_requested()) {
      expire_pair_sessions(std::chrono::steady_clock::now());
    }
  }

  /**
   * @brief Read the protected game entry and check its launcher without modifying a running application.
   *
   * @return True if the registered game has an available launcher.
   */
  bool registered_game_launcher_available();

  std::expected<void, pairing_window_error_e> open_pairing_window(std::string session_id, std::string address, std::string pin, std::chrono::seconds ttl, pairing_entry_e entry) {
    // Join the previous worker after releasing the registry and certificate locks.
    std::jthread retired;
    auto wipe = util::fail_guard([&] {
      OPENSSL_cleanse(pin.data(), pin.size());
    });
    if (config::sunshine.flags[config::flag::FRESH_STATE]) {
      return std::unexpected(pairing_window_error_e::conflict);
    }
    boost::system::error_code ec;
    const auto peer = net::normalize_address(boost::asio::ip::make_address(address, ec));
    if (!is_valid_pairing_session_id(session_id) || !is_valid_pairing_pin(pin) || address.find('\0') != std::string::npos || ec || peer.is_unspecified() || peer.is_multicast() || peer == boost::asio::ip::address_v4::broadcast() || ttl <= 0s || ttl > PAIRING_WINDOW_MAX_TTL) {
      return std::unexpected(pairing_window_error_e::conflict);
    }
    const bool ready = entry == pairing_entry_e::desktop || registered_game_launcher_available();
    std::lock_guard lock {map_id_sess_mutex()};
    const auto now = std::chrono::steady_clock::now();
    expire_pair_sessions_unlocked(now);
    if (pairing_window && (pairing_window->session_id == session_id || pairing_window->status == "waiting" || pairing_window->status == "pairing")) {
      return std::unexpected(pairing_window_error_e::conflict);
    }
    std::lock_guard auth_lock {client_auth_mutex()};
    if (!map_id_sess.empty() || !client_root.named_devices.empty()) {
      return std::unexpected(pairing_window_error_e::conflict);
    }
    if (!ready) {
      return std::unexpected(pairing_window_error_e::game_launcher_unavailable);
    }
    const auto deadline = now + ttl;
    retired = std::exchange(window_timer(), std::jthread {await_window_expiration, deadline});
    retired.request_stop();
    auto &window = pairing_window.emplace();
    window.session_id = std::move(session_id);
    window.address = peer.to_string();
    window.opened = std::chrono::system_clock::now();
    window.deadline = deadline;
    window.entry = entry;
    window.pin = pin;
    return {};
  }

  nlohmann::json pairing_window_status(std::string_view session_id) {
    std::lock_guard lock {map_id_sess_mutex()};
    expire_pair_sessions_unlocked(std::chrono::steady_clock::now());
    if (!pairing_window || pairing_window->session_id != session_id) {
      return nlohmann::json::object();
    }
    nlohmann::json result {{"status", pairing_window->status}, {"entryType", entry_name(pairing_window->entry)}};
    if (pairing_window->status == "paired") {
      result["clientUuid"] = pairing_window->client_uuid;
    }
    return result;
  }

  /** @brief Erase the one in-flight managed handshake while holding the registry lock. */
  void abort_window_handshake() {
    if (pairing_window->status == "pairing") {
      map_id_sess.erase(pairing_window->candidate);
    }
  }

  /**
   * @brief Destroy the current window and join its timer outside the registry lock.
   * @param session_id Optional required owner. The service stops its current lease regardless of owner.
   * @return True when a matching window was closed.
   */
  bool stop_pairing_window(std::optional<std::string_view> session_id) {
    std::jthread retired;
    std::lock_guard lock {map_id_sess_mutex()};
    if (!pairing_window || (session_id && pairing_window->session_id != *session_id)) {
      return false;
    }
    if (pairing_window->status == "paired") {
      // Deny new launches even if the controller dies between DELETE and unpair.
      // This never erases the durable record or certifies that cleanup is complete.
      std::lock_guard auth_lock {client_auth_mutex()};
      for (auto &client : client_root.named_devices) {
        if (client.uuid == pairing_window->client_uuid && client.name == pairing_window->session_id && instance_client(client)) {
          client.revoke_pending = true;
          rebuild_client_cert_chain();
          break;
        }
      }
    }
    abort_window_handshake();
    pairing_window->clear_pin();
    pairing_window.reset();
    retired = std::move(window_timer());
    retired.request_stop();
    return true;
  }

  bool close_pairing_window(std::string_view session_id) {
    return stop_pairing_window(session_id);
  }

  bool is_valid_pairing_name(const std::string_view name) {
    return !name.empty() && name.size() <= MAX_PAIRING_CLIENT_NAME_SIZE;
  }

  void expire_pair_sessions(const std::chrono::steady_clock::time_point now) {
    std::scoped_lock lock {map_id_sess_mutex()};
    expire_pair_sessions_unlocked(now);
  }

  std::vector<pending_pairing_t> get_pending_pairings() {
    std::scoped_lock lock {map_id_sess_mutex()};
    expire_pair_sessions_unlocked(std::chrono::steady_clock::now());

    std::vector<const pair_session_t *> pending_sessions;
    pending_sessions.reserve(map_id_sess.size());
    for (const auto &[_, sess] : map_id_sess) {
      if (sess.last_phase == PAIR_PHASE::NONE) {
        pending_sessions.push_back(&sess);
      }
    }
    std::ranges::sort(pending_sessions, {}, [](const pair_session_t *sess) {
      return sess->async_insert_pin.expires_at;
    });

    std::vector<pending_pairing_t> result;
    result.reserve(pending_sessions.size());
    for (const auto *sess : pending_sessions) {
      result.push_back({
        .id = sess->async_insert_pin.id,
        .name = sess->async_insert_pin.device_name,
        .address = sess->async_insert_pin.address,
      });
    }
    return result;
  }

  bool cancel_pairing(const std::string_view pairing_id) {
    if (!is_valid_pairing_id(pairing_id)) {
      return false;
    }

    std::scoped_lock lock {map_id_sess_mutex()};
    expire_pair_sessions_unlocked(std::chrono::steady_clock::now());

    const auto sess_it = std::ranges::find_if(map_id_sess, [&](const auto &entry) {
      return entry.second.last_phase == PAIR_PHASE::NONE && entry.second.async_insert_pin.id == pairing_id;
    });
    if (sess_it == map_id_sess.end()) {
      return false;
    }

    pt::ptree tree;
    tree.put("root.paired", 0);
    tree.put("root.<xmlattr>.status_code", 400);
    tree.put("root.<xmlattr>.status_message", "Pairing request cancelled by operator");
    write_pairing_response(sess_it->second, tree);
    complete_pairing(sess_it->second, false);
    map_id_sess.erase(sess_it);
    return true;
  }

  void remove_session(const pair_session_t &sess) {
    std::scoped_lock lock {map_id_sess_mutex()};
    if (const auto sess_it = map_id_sess.find(sess.client.uniqueID); sess_it != map_id_sess.end()) {
      complete_pairing(sess_it->second, false);
      map_id_sess.erase(sess_it);
    }
  }

  /**
   * @brief Return the GameStream pairing failure response.
   *
   * @param sess Pairing session that owns the request state.
   * @param tree XML property tree used for the response body.
   * @param status_msg Status msg.
   */
  void fail_pair(pair_session_t &sess, pt::ptree &tree, const std::string &status_msg) {
    tree.put("root.paired", 0);
    tree.put("root.<xmlattr>.status_code", 400);
    tree.put("root.<xmlattr>.status_message", status_msg);
    sess.failed = true;
    complete_pairing(sess, false);
  }

  /**
   * @brief Return the server certificate text for pairing responses.
   *
   * @param sess Pairing session that owns the request state.
   * @param tree XML property tree used for the response body.
   * @param pin PIN supplied by the client during pairing.
   */
  void getservercert(pair_session_t &sess, pt::ptree &tree, const std::string &pin) {
    if (sess.last_phase != PAIR_PHASE::NONE) {
      fail_pair(sess, tree, "Out of order call to getservercert");
      return;
    }
    sess.last_phase = PAIR_PHASE::GETSERVERCERT;

    if (sess.async_insert_pin.salt.size() < 32) {
      fail_pair(sess, tree, "Salt too short");
      return;
    }

    std::string_view salt_view {sess.async_insert_pin.salt.data(), 32};

    auto salt = util::from_hex<std::array<uint8_t, 16>>(salt_view, true);

    auto key = crypto::gen_aes_key(salt, pin);
    sess.cipher_key = std::make_unique<crypto::aes_t>(key);

    tree.put("root.paired", 1);
    tree.put("root.plaincert", util::hex_vec(conf_intern.servercert, true));
    tree.put("root.<xmlattr>.status_code", 200);
  }

  /**
   * @brief Handle the client-challenge phase of GameStream pairing.
   *
   * @param sess Pairing session that owns the request state.
   * @param tree XML property tree used for the response body.
   * @param challenge Client challenge bytes from the pairing request.
   */
  void clientchallenge(pair_session_t &sess, pt::ptree &tree, const std::string &challenge) {
    if (sess.last_phase != PAIR_PHASE::GETSERVERCERT) {
      fail_pair(sess, tree, "Out of order call to clientchallenge");
      return;
    }
    sess.last_phase = PAIR_PHASE::CLIENTCHALLENGE;

    if (!sess.cipher_key) {
      fail_pair(sess, tree, "Cipher key not set");
      return;
    }
    crypto::cipher::ecb_t cipher(*sess.cipher_key, false);

    std::vector<uint8_t> decrypted;
    cipher.decrypt(challenge, decrypted);

    auto x509 = crypto::x509(conf_intern.servercert);
    auto sign = crypto::signature(x509);
    auto serversecret = crypto::rand(16);

    decrypted.insert(std::end(decrypted), std::begin(sign), std::end(sign));
    decrypted.insert(std::end(decrypted), std::begin(serversecret), std::end(serversecret));

    auto hash = crypto::hash({(char *) decrypted.data(), decrypted.size()});
    auto serverchallenge = crypto::rand(16);

    std::string plaintext;
    plaintext.reserve(hash.size() + serverchallenge.size());

    plaintext.insert(std::end(plaintext), std::begin(hash), std::end(hash));
    plaintext.insert(std::end(plaintext), std::begin(serverchallenge), std::end(serverchallenge));

    std::vector<uint8_t> encrypted;
    cipher.encrypt(plaintext, encrypted);

    sess.serversecret = std::move(serversecret);
    sess.serverchallenge = std::move(serverchallenge);

    tree.put("root.paired", 1);
    tree.put("root.challengeresponse", util::hex_vec(encrypted, true));
    tree.put("root.<xmlattr>.status_code", 200);
  }

  /**
   * @brief Handle the server-challenge response phase of GameStream pairing.
   *
   * @param sess Pairing session that owns the request state.
   * @param tree XML property tree used for the response body.
   * @param encrypted_response Encrypted response.
   */
  void serverchallengeresp(pair_session_t &sess, pt::ptree &tree, const std::string &encrypted_response) {
    if (sess.last_phase != PAIR_PHASE::CLIENTCHALLENGE) {
      fail_pair(sess, tree, "Out of order call to serverchallengeresp");
      return;
    }
    sess.last_phase = PAIR_PHASE::SERVERCHALLENGERESP;

    if (!sess.cipher_key || sess.serversecret.empty()) {
      fail_pair(sess, tree, "Cipher key or serversecret not set");
      return;
    }

    std::vector<uint8_t> decrypted;
    crypto::cipher::ecb_t cipher(*sess.cipher_key, false);

    cipher.decrypt(encrypted_response, decrypted);

    sess.clienthash = std::move(decrypted);

    auto serversecret = sess.serversecret;
    auto sign = crypto::sign256(crypto::pkey(conf_intern.pkey), serversecret);

    serversecret.insert(std::end(serversecret), std::begin(sign), std::end(sign));

    tree.put("root.pairingsecret", util::hex_vec(serversecret, true));
    tree.put("root.paired", 1);
    tree.put("root.<xmlattr>.status_code", 200);
  }

  /**
   * @brief Handle the client pairing-secret phase of GameStream pairing.
   *
   * @param sess Pairing session that owns the request state.
   * @param tree XML property tree used for the response body.
   * @param client_pairing_secret Client pairing secret.
   * @param exclusive_deadline Final instant before which the managed handshake must complete, if scoped.
   * @param entry Host-selected role for managed pairing, absent for manual pairing.
   * @return The persisted client UUID, or an empty string if the pairing was rejected.
   */
  std::string clientpairingsecret(pair_session_t &sess, pt::ptree &tree, const std::string &client_pairing_secret, std::optional<std::chrono::steady_clock::time_point> exclusive_deadline, std::optional<pairing_entry_e> entry) {
    if (sess.last_phase != PAIR_PHASE::SERVERCHALLENGERESP) {
      fail_pair(sess, tree, "Out of order call to clientpairingsecret");
      return {};
    }
    sess.last_phase = PAIR_PHASE::CLIENTPAIRINGSECRET;

    auto &client = sess.client;

    if (client_pairing_secret.size() <= 16) {
      fail_pair(sess, tree, "Client pairing secret too short");
      return {};
    }

    std::string_view secret {client_pairing_secret.data(), 16};
    std::string_view sign {client_pairing_secret.data() + secret.size(), client_pairing_secret.size() - secret.size()};

    auto x509 = crypto::x509(client.cert);
    if (!x509) {
      fail_pair(sess, tree, "Invalid client certificate");
      return {};
    }
    auto x509_sign = crypto::signature(x509);

    std::string data;
    data.reserve(sess.serverchallenge.size() + x509_sign.size() + secret.size());

    data.insert(std::end(data), std::begin(sess.serverchallenge), std::end(sess.serverchallenge));
    data.insert(std::end(data), std::begin(x509_sign), std::end(x509_sign));
    data.insert(std::end(data), std::begin(secret), std::end(secret));

    auto hash = crypto::hash(data);

    // if hash not correct, probably MITM
    bool same_hash = hash.size() == sess.clienthash.size() && std::equal(hash.begin(), hash.end(), sess.clienthash.begin());
    auto verify = crypto::verify256(crypto::x509(client.cert), secret, sign);
    std::string uuid;
    if (same_hash && verify) {
      // The client is now successfully paired and will be authorized to connect
      uuid = add_authorized_client(client.name, std::move(client.cert), exclusive_deadline, entry);
    }

    tree.put("root.paired", uuid.empty() ? 0 : 1);
    tree.put("root.<xmlattr>.status_code", 200);
    complete_pairing(sess, !uuid.empty());
    return uuid;
  }

  template<class T>
  struct tunnel;

  /**
   * @brief HTTPS tunnel session used for encrypted client requests.
   */
  template<>
  struct tunnel<SunshineHTTPS> {
    static auto constexpr to_string = "HTTPS"sv;  ///< To string.
  };

  /**
   * @brief Plain HTTP server wrapper used for non-TLS endpoints.
   */
  template<>
  struct tunnel<SimpleWeb::HTTP> {
    static auto constexpr to_string = "NONE"sv;  ///< To string.
  };

  /**
   * @brief Trace the transport, method and route without recording pairing or stream keys.
   *
   * @param request HTTP request data from the client.
   */
  template<class T>
  void print_req(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    BOOST_LOG(debug) << "TUNNEL :: "sv << tunnel<T>::to_string;

    BOOST_LOG(debug) << "METHOD :: "sv << request->method;
    BOOST_LOG(debug) << "DESTINATION :: "sv << request->path;
  }

  /**
   * @brief Return a GameStream HTTP not-found response.
   *
   * @param response HTTP response object to populate.
   * @param request HTTP request data from the client.
   */
  template<class T>
  void not_found(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    print_req<T>(request);

    pt::ptree tree;
    tree.put("root.<xmlattr>.status_code", 404);

    write_game_xml(response, tree);
  }

  /**
   * @brief Consume the window PIN for one new, matching certificate exchange under the pairing mutex.
   * @param sess Incoming handshake and numeric peer address.
   * @param received Time at which the server finished reading this request's headers.
   * @param tree Immediate GameStream reply to the peer.
   */
  void start_window_pairing(pair_session_t sess, std::chrono::system_clock::time_point received, pt::ptree &tree) {
    auto &window = *pairing_window;
    if (received < window.opened || window.address != sess.async_insert_pin.address) {
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      return;
    }
    if (window.status != "waiting") {
      if (window.status == "pairing") {
        abort_window_handshake();
        window.status = "failed";
      }
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 409);
      return;
    }
    window.candidate = sess.client.uniqueID;
    window.status = "pairing";
    sess.client.name = window.session_id;
    sess.async_insert_pin.response = std::monostate {};
    sess.async_insert_pin.expires_at = window.deadline;
    auto &candidate = map_id_sess.emplace(window.candidate, std::move(sess)).first->second;
    getservercert(candidate, tree, window.pin);
    window.clear_pin();
    if (candidate.failed) {
      abort_window_handshake();
      window.status = "failed";
    }
  }

  /**
   * @brief Start a GameStream pairing session for a `getservercert` request.
   *
   * @tparam T HTTP server transport type.
   * @param response HTTP response retained while Web UI PIN approval is pending.
   * @param request HTTP request containing the client pairing parameters.
   * @param args Parsed request query parameters.
   * @param tree XML property tree used for immediate responses.
   * @param unique_id Client-provided pairing-session identifier.
   * @return `true` when the response remains pending for Web UI PIN approval.
   */
  template<class T>
  bool start_pairing_session(
    const std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> &response,
    const std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> &request,
    const args_t &args,
    pt::ptree &tree,
    const std::string &unique_id
  ) {
    const bool pin_stdin = config::sunshine.flags[config::flag::PIN_STDIN];
    auto make_session = [&]() {
      pair_session_t fresh_sess;
      fresh_sess.client.uniqueID = unique_id;
      fresh_sess.client.cert = util::from_hex_vec(get_arg(args, "clientcert"), true);
      fresh_sess.async_insert_pin.salt = get_arg(args, "salt");
      fresh_sess.async_insert_pin.device_name = get_arg(args, "devicename");
      fresh_sess.async_insert_pin.address = net::addr_to_normalized_string(request->remote_endpoint().address());
      if (!pin_stdin) {
        fresh_sess.async_insert_pin.response = response;
      }

      return fresh_sess;
    };

    std::string pairing_id;
    pair_session_insert_e insert_result;
    {
      std::lock_guard registry {map_id_sess_mutex()};
      expire_pair_sessions_unlocked(std::chrono::steady_clock::now());
      if (pairing_window) {
        start_window_pairing(make_session(), request->header_read_time, tree);
        return false;
      }
      insert_result = insert_pair_session_unlocked(make_session(), pairing_id);
      if (insert_result == pair_session_insert_e::ALREADY_EXISTS && evict_abandoned_pair_session_unlocked(unique_id)) {
        insert_result = insert_pair_session_unlocked(make_session(), pairing_id);
      }
    }
    switch (insert_result) {
      using enum pair_session_insert_e;

      case ALREADY_EXISTS:
        tree.put("root.paired", 0);
        tree.put("root.<xmlattr>.status_code", 409);
        tree.put("root.<xmlattr>.status_message", "A pairing session with this uniqueid already exists");
        return false;
      case FULL:
        tree.put("root.paired", 0);
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", "Too many pending pairing sessions");
        return false;
      case ADDED:
        break;
      default:
        // All enumerators are handled above; any other value cannot occur.
        std::unreachable();
    }

    if (!pin_stdin) {
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
      system_tray::update_tray_require_pin();
#endif
      return true;
    }

    std::string pin;
    std::cout << "Please insert pin: "sv;
    std::getline(std::cin, pin);

    std::scoped_lock lock {map_id_sess_mutex()};
    expire_pair_sessions_unlocked(std::chrono::steady_clock::now());
    const auto sess_it = map_id_sess.find(unique_id);
    if (sess_it == map_id_sess.end() || sess_it->second.async_insert_pin.id != pairing_id) {
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 408);
      tree.put("root.<xmlattr>.status_message", "Pairing session expired");
      return false;
    }

    getservercert(sess_it->second, tree, pin);
    if (sess_it->second.failed) {
      map_id_sess.erase(sess_it);
    }
    return false;
  }

  /**
   * @brief Dispatch the top-level GameStream pairing request by phase.
   *
   * @param response HTTP response object to populate.
   * @param request HTTP request data from the client.
   */
  template<class T>
  void pair(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    print_req<T>(request);

    pt::ptree tree;

    auto fg = util::fail_guard([&tree, &response]() {
      write_game_xml(response, tree);
    });

    auto args = request->parse_query_string();
    if (args.find("uniqueid"s) == std::end(args)) {
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing uniqueid parameter");

      return;
    }

    auto uniqID {get_arg(args, "uniqueid")};

    const auto phrase_it = args.find("phrase");
    if (phrase_it != std::end(args) && phrase_it->second == "getservercert"sv) {
      if (start_pairing_session<T>(response, request, args, tree, uniqID)) {
        fg.disable();
      }
      return;
    }
    if (phrase_it != std::end(args) && phrase_it->second == "pairchallenge"sv) {
      tree.put("root.paired", 1);
      tree.put("root.<xmlattr>.status_code", 200);
      return;
    }

    std::scoped_lock lock {map_id_sess_mutex()};
    expire_pair_sessions_unlocked(std::chrono::steady_clock::now());
    auto sess_it = map_id_sess.find(uniqID);
    if (sess_it == std::end(map_id_sess)) {
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Invalid uniqueid");

      return;
    }

    bool pairing_complete = false;
    if (pairing_window && pairing_window->address != net::addr_to_normalized_string(request->remote_endpoint().address())) {
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      return;
    }
    if (const auto challenge_it = args.find("clientchallenge"); challenge_it != std::end(args)) {
      auto challenge = util::from_hex_vec(challenge_it->second, true);
      clientchallenge(sess_it->second, tree, challenge);
    } else if (const auto response_it = args.find("serverchallengeresp"); response_it != std::end(args)) {
      auto encrypted_response = util::from_hex_vec(response_it->second, true);
      serverchallengeresp(sess_it->second, tree, encrypted_response);
    } else if (const auto secret_it = args.find("clientpairingsecret"); secret_it != std::end(args)) {
      auto pairingsecret = util::from_hex_vec(secret_it->second, true);
      const auto deadline = pairing_window ? std::optional {pairing_window->deadline} : std::nullopt;
      auto uuid = clientpairingsecret(sess_it->second, tree, pairingsecret, deadline, pairing_window ? std::optional {pairing_window->entry} : std::nullopt);
      if (pairing_window && !uuid.empty()) {
        pairing_window->client_uuid = std::move(uuid);
        pairing_window->status = "paired";
      }
      pairing_complete = true;
    } else {
      fail_pair(sess_it->second, tree, "Invalid pairing request");
    }

    if (pairing_complete || sess_it->second.failed) {
      if (pairing_window && pairing_window->status == "pairing") {
        pairing_window->status = std::chrono::steady_clock::now() >= pairing_window->deadline ? "expired" : "failed";
      }
      map_id_sess.erase(sess_it);
    }
  }

  bool pin(const std::string_view pairing_id, const std::string &pin, std::string name) {
    if (!is_valid_pairing_id(pairing_id) || !is_valid_pairing_pin(pin) || !is_valid_pairing_name(name)) {
      return false;
    }

    std::shared_ptr<pairing_completion_t> completion;
    auto completion_deadline = std::chrono::steady_clock::time_point::min();
    {
      std::scoped_lock lock {map_id_sess_mutex()};
      const auto now = std::chrono::steady_clock::now();
      expire_pair_sessions_unlocked(now);
      const auto sess_it = std::ranges::find_if(map_id_sess, [&](const auto &entry) {
        return entry.second.last_phase == PAIR_PHASE::NONE && entry.second.async_insert_pin.id == pairing_id;
      });
      if (sess_it == map_id_sess.end()) {
        return false;
      }

      auto &sess = sess_it->second;
      pt::ptree tree;
      getservercert(sess, tree, pin);
      if (!sess.failed) {
        sess.client.name = std::move(name);
      }

      if (!write_pairing_response(sess, tree) || sess.failed) {
        complete_pairing(sess, false);
        map_id_sess.erase(sess_it);
        return false;
      }

      completion = sess.completion;
      completion_deadline = std::min(sess.async_insert_pin.expires_at, now + config::stream.ping_timeout);
    }

    {
      std::unique_lock lock {completion->mutex};
      if (completion->condition.wait_until(lock, completion_deadline, [&completion]() {
            return completion->result.has_value();
          })) {
        return *completion->result;
      }
    }

    std::scoped_lock lock {map_id_sess_mutex()};
    if (const auto sess_it = std::ranges::find_if(map_id_sess, [&](const auto &entry) {
          return entry.second.async_insert_pin.id == pairing_id && entry.second.completion == completion;
        });
        sess_it != map_id_sess.end()) {
      complete_pairing(sess_it->second, false);
      map_id_sess.erase(sess_it);
    }
    return false;
  }

  uint32_t get_codec_mode_flags() {
    uint32_t codec_mode_flags = SCM_H264;
    if (video::last_encoder_probe_supported_yuv444_for_codec[0]) {
      codec_mode_flags |= SCM_H264_HIGH8_444;
    }
    if (video::active_hevc_mode >= 2) {
      codec_mode_flags |= SCM_HEVC;
      if (video::last_encoder_probe_supported_yuv444_for_codec[1]) {
        codec_mode_flags |= SCM_HEVC_REXT8_444;
      }
    }
    if ((video::active_hevc_mode == 3 || video::active_hevc_mode == 5) && video::last_encoder_probe_supported_dynamic_range_for_codec[1]) {
      codec_mode_flags |= SCM_HEVC_MAIN10;
    }
    if ((video::active_hevc_mode == 4 || video::active_hevc_mode == 5) && video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec[1]) {
      codec_mode_flags |= SCM_HEVC_REXT10_444;
    }

    if (video::active_av1_mode >= 2) {
      codec_mode_flags |= SCM_AV1_MAIN8;
      if (video::last_encoder_probe_supported_yuv444_for_codec[2]) {
        codec_mode_flags |= SCM_AV1_HIGH8_444;
      }
    }
    if ((video::active_av1_mode == 3 || video::active_av1_mode == 5) && video::last_encoder_probe_supported_dynamic_range_for_codec[2]) {
      codec_mode_flags |= SCM_AV1_MAIN10;
    }
    if ((video::active_av1_mode == 4 || video::active_av1_mode == 5) && video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec[2]) {
      codec_mode_flags |= SCM_AV1_HIGH10_444;
    }
    return codec_mode_flags;
  }

  /**
   * @brief The single application allowed by a certificate's lease, or ordinary unfiltered discovery.
   */
  struct app_access_t {
    bool restricted;  ///< Enforce a registered entry even when it is missing from the catalog.
    const proc::ctx_t *app;  ///< Selected catalog entry, valid under the session lifecycle mutex.
    bool requires_game_launcher = false;  ///< Only the managed game role depends on the separately installed launcher.
  };

  /**
   * @brief Find the requested lease entry in the protected application catalog.
   * @param apps Applications parsed from the current catalog.
   * @param entry Role authorized for the lease.
   * @return The selected entry, or null for an absent role or incompatible catalog.
   */
  const proc::ctx_t *registered_entry(const std::vector<proc::ctx_t> &apps, pairing_entry_e entry) {
    const proc::ctx_t *game = nullptr;
    const proc::ctx_t *desktop = nullptr;
    for (const auto &app : apps) {
      if (app.allow_client_quit || app.elevated || !app.prep_cmds.empty() || !app.detached.empty()) {
        return nullptr;
      }
      if (app.name == "云游戏" && !app.cmd.empty() && !game) {
        game = &app;
      } else if (app.name == "云桌面" && app.cmd.empty() && !desktop) {
        desktop = &app;
      } else {
        return nullptr;
      }
    }
    return entry == pairing_entry_e::desktop ? desktop : game;
  }

  /**
   * @brief Inspect only the quoted executable registered by the managed installer, without launching it or searching PATH.
   * @param app Game entry selected by the registered catalog.
   * @return True if the registered executable is an available regular file.
   */
  bool launcher_available(const proc::ctx_t &app) {
    std::string_view command = app.cmd;
    if (command.size() < 3 || command.front() != '"' || command.back() != '"') {
      return false;
    }
    command.remove_prefix(1);
    command.remove_suffix(1);
    if (command.contains('"') || command.contains('\0') || !boost::iequals(command.substr(command.find_last_of("/\\") + 1), "denbar-launcher.exe"sv)) {
      return false;
    }
    try {
      const fs::path path {std::u8string {command.begin(), command.end()}};
      if (!path.is_absolute()) {
        return false;
      }
#ifdef _WIN32
      // Only local drive paths can come from the Windows installer. Never probe a network or device path.
      const auto drive = path.root_name().native();
      if (drive.size() != 2 || drive[1] != L':') {
        return false;
      }
#endif
      std::error_code ec;
      return fs::is_regular_file(fs::symlink_status(path, ec));
    } catch (const fs::filesystem_error &) {
      return false;
    }
  }

  bool registered_game_launcher_available() {
    const auto catalog = proc::parse(config::stream.file_apps);
    const auto game = catalog ? registered_entry(catalog->get_apps(), pairing_entry_e::game) : nullptr;
    return game && launcher_available(*game);
  }

  /**
   * @brief Select the registered launch target using the authenticated client record.
   * @param identity Current TLS certificate and its stored lease entry.
   * @param refresh_catalog Re-read the administrator's application file under the lifecycle mutex.
   * @return One authorized app, an unavailable restricted entry, or an unrestricted legacy catalog.
   */
  app_access_t app_access(const request_identity_t &identity, bool refresh_catalog) {
    if (refresh_catalog) {
      proc::refresh(config::stream.file_apps);
    }
    const auto &apps = proc::proc.get_apps();
    const bool legacy_single = apps.size() == 1 && !apps.front().allow_client_quit;
    if (!identity.entry && !config::stream.require_registered_app) {
      return {legacy_single, legacy_single ? &apps.front() : nullptr};
    }
    if (!identity.entry && legacy_single && apps.front().name != "云桌面" && apps.front().name != "云游戏") {
      return {true, &apps.front()};  // Preserve pre-existing single-entry managed deployments.
    }
    const auto role = identity.entry.value_or(pairing_entry_e::game);
    return {true, registered_entry(apps, role), role == pairing_entry_e::game};
  }

  /**
   * @brief Build the GameStream server-info response.
   *
   * @param response HTTP response object to populate.
   * @param request HTTP request data from the client.
   */
  template<class T>
  void serverinfo(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    print_req<T>(request);

    int pair_status = 0;
    if constexpr (std::is_same_v<SunshineHTTPS, T>) {
      auto args = request->parse_query_string();
      auto clientID = args.find("uniqueid"s);

      if (clientID != std::end(args)) {
        pair_status = 1;
      }
    }

    auto local_endpoint = request->local_endpoint();

    pt::ptree tree;

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put("root.hostname", config::nvhttp.sunshine_name);

    tree.put("root.appversion", VERSION);
    tree.put("root.GfeVersion", GFE_VERSION);
    tree.put("root.uniqueid", http::unique_id);
    tree.put("root.HttpsPort", net::map_port(PORT_HTTPS));
    tree.put("root.ExternalPort", net::map_port(PORT_HTTP));
    tree.put("root.MaxLumaPixelsHEVC", video::active_hevc_mode > 1 ? "1869449984" : "0");

    // Only include the MAC address for requests sent from paired clients over HTTPS.
    // For HTTP requests, use a placeholder MAC address that Moonlight knows to ignore.
    if constexpr (std::is_same_v<SunshineHTTPS, T>) {
      tree.put("root.mac", platf::get_mac_address(net::addr_to_normalized_string(local_endpoint.address())));
    } else {
      tree.put("root.mac", "00:00:00:00:00:00");
    }

    // Moonlight clients track LAN IPv6 addresses separately from LocalIP which is expected to
    // always be an IPv4 address. If we return that same IPv6 address here, it will clobber the
    // stored LAN IPv4 address. To avoid this, we need to return an IPv4 address in this field
    // when we get a request over IPv6.
    //
    // HACK: We should return the IPv4 address of local interface here, but we don't currently
    // have that implemented. For now, we will emulate the behavior of GFE+GS-IPv6-Forwarder,
    // which returns 127.0.0.1 as LocalIP for IPv6 connections. Moonlight clients with IPv6
    // support know to ignore this bogus address.
    if (local_endpoint.address().is_v6() && !local_endpoint.address().to_v6().is_v4_mapped()) {
      tree.put("root.LocalIP", "127.0.0.1");
    } else {
      tree.put("root.LocalIP", net::addr_to_normalized_string(local_endpoint.address()));
    }

    const uint32_t codec_mode_flags = get_codec_mode_flags();
    tree.put("root.ServerCodecModeSupport", codec_mode_flags);

    if (!config::nvhttp.external_ip.empty()) {
      tree.put("root.ExternalIP", config::nvhttp.external_ip);
    }

    std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
    const auto current_appid = proc::proc.running();
    int visible_appid = current_appid;
    if constexpr (std::is_same_v<SunshineHTTPS, T>) {
      if (current_appid) {
        const auto identity = request_identity(request);
        if (!identity) {
          visible_appid = 0;
        } else if (identity->entry || config::stream.require_registered_app) {
          const auto access = app_access(*identity, true);
          if (!access.app || access.app->id != std::to_string(current_appid)) {
            visible_appid = 0;
          }
        }
      }
    } else if (config::stream.require_registered_app) {
      visible_appid = 0;  // Public discovery has no authenticated lease.
    }
    tree.put("root.PairStatus", pair_status);
    tree.put("root.currentgame", visible_appid);
    tree.put("root.state", current_appid > 0 ? "SUNSHINE_SERVER_BUSY" : "SUNSHINE_SERVER_FREE");

    write_game_xml(response, tree);
  }

  /**
   * @brief Compute the display and enrollment fingerprint of an X.509 certificate.
   * @param certificate Parsed public certificate.
   * @return Uppercase SHA-256 of DER in digest order, or empty if unavailable.
   */
  std::string certificate_sha256(const X509 *certificate) {
    std::array<unsigned char, 32> digest {};
    unsigned int size {};
    if (!certificate || X509_digest(certificate, EVP_sha256(), digest.data(), &size) != 1 || size != digest.size()) {
      return {};
    }
    return util::hex_vec(digest, true);
  }

  /**
   * @brief Read exactly one PEM certificate, rejecting private keys, bundles and trailing data.
   * @param pem Public certificate supplied for out-of-band provisioning.
   * @return Parsed certificate, or null when the envelope or certificate is invalid.
   */
  crypto::x509_t direct_public_certificate(std::string_view pem) {
    constexpr auto begin = "-----BEGIN CERTIFICATE-----"sv;
    constexpr auto end = "-----END CERTIFICATE-----"sv;
    const auto first = pem.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos || pem.size() > 16384) {
      return {};
    }
    pem = pem.substr(first, pem.find_last_not_of(" \t\r\n") - first + 1);
    if (!pem.starts_with(begin) || !pem.ends_with(end)) {
      return {};
    }
    const auto body = pem.substr(begin.size(), pem.size() - begin.size() - end.size());
    if (body.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=\r\n") != std::string_view::npos) {
      return {};
    }
    return crypto::x509(pem);
  }

  std::expected<std::string, direct_desktop_error_e> set_direct_desktop(bool grant, std::string_view fingerprint, std::string_view certificate_pem) {
    using error = direct_desktop_error_e;
    if (fingerprint.size() != 64 || fingerprint.find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos || (!grant && !certificate_pem.empty())) {
      return std::unexpected(error::invalid);
    }
    std::string canonical;
    if (!certificate_pem.empty()) {
      auto certificate = direct_public_certificate(certificate_pem);
      if (!certificate || !boost::iequals(certificate_sha256(certificate.get()), fingerprint)) {
        return std::unexpected(error::invalid);
      }
      canonical = crypto::pem(certificate);
    }

    std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
    std::string revoked_cert;
    auto stop_transport = util::fail_guard([&] {
      if (!revoked_cert.empty()) {
        rtsp_stream::terminate_sessions_by_cert(revoked_cert);
      }
    });
    std::lock_guard registry(map_id_sess_mutex());
    expire_pair_sessions_unlocked(std::chrono::steady_clock::now());
    std::lock_guard auth(client_auth_mutex());
    if (config::sunshine.flags[config::flag::FRESH_STATE] || (grant && !config::stream.require_registered_app)) {
      return std::unexpected(error::conflict);
    }
    auto candidate = client_root;
    auto &clients = candidate.named_devices;
    auto target = clients.end();
    bool other_restricted = false;
    for (auto it = clients.begin(); it != clients.end(); ++it) {
      const auto digest = certificate_sha256(crypto::x509(it->cert).get());
      if (!boost::iequals(digest, fingerprint)) {
        other_restricted |= it->entry_type.has_value() || it->direct_origin.has_value();
        continue;
      }
      if (target != clients.end()) {
        return std::unexpected(error::conflict);
      }
      target = it;
    }
    if (target != clients.end() && (!valid_client_entry(*target) || (target->entry_type && !target->direct_origin))) {
      return std::unexpected(error::conflict);
    }

    std::string uuid;
    if (grant) {
      if (target != clients.end()) {
        if (!target->enabled || target->revoke_pending) {
          return std::unexpected(error::conflict);
        }
        if (target->direct_origin) {
          return target->uuid;
        }
      }
      if (other_restricted || !map_id_sess.empty() || (pairing_window && (pairing_window->status == "waiting" || pairing_window->status == "pairing")) || proc::proc.running() > 0 || denbar::session_gate().state() != denbar::admission_state_e::idle) {
        return std::unexpected(error::conflict);
      }
      if (target == clients.end()) {
        if (canonical.empty()) {
          return std::unexpected(error::not_found);
        }
        auto &imported = clients.emplace_back();
        imported.name = "RK3576";
        imported.cert = std::move(canonical);
        imported.uuid = uuid_util::uuid_t::generate().string();
        imported.direct_origin = "imported";
        target = std::prev(clients.end());
      } else {
        target->direct_origin = "paired";
      }
      target->entry_type = "desktop";
      uuid = target->uuid;
    } else {
      if (target == clients.end()) {
        return std::string {};
      }
      uuid = target->uuid;
      if (!target->direct_origin) {
        return uuid;
      }
      auto &current = client_root.named_devices[static_cast<std::size_t>(target - clients.begin())];
      revoked_cert = current.cert;
      current.revoke_pending = true;
      if (*target->direct_origin == "imported") {
        clients.erase(target);
      } else {
        target->entry_type.reset();
        target->direct_origin.reset();
        target->revoke_pending = false;
      }
    }

    if (!save_state(std::nullopt, std::nullopt, &candidate)) {
      return std::unexpected(error::storage);
    }
    client_root = std::move(candidate);
    rebuild_client_cert_chain();
    return uuid;
  }

  namespace {
    std::string application_owner;  ///< Session name captured at launch while the lifecycle mutex is held.
    std::string media_digest;  ///< DER digest of the certificate loaded by this media process.
#ifdef SUNSHINE_TESTS
    std::atomic_bool synthetic_display {};  ///< Only tests may replace display setup and the hardware encoder probe.
#endif

    /** @brief Prepare a physical display only for the first real session. */
    bool prepare_display(bool first_session) {
#ifdef SUNSHINE_TESTS
      return first_session && !synthetic_display.load();
#else
      return first_session;
#endif
    }

#ifdef _WIN32
    /**
     * @brief Check the access and sharing required for a staged ReplaceFile without writing a probe into trust.
     * @param path Absolute path to the existing media state file.
     * @return Whether the file can be replaced and the directory can accept a staged file.
     */
    bool replaceable_state(const fs::path &path) {
      const auto permitted = [](const fs::path &target, DWORD access, bool directory) {
        const auto handle = CreateFileW(target.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
          return false;
        }
        const auto close = util::fail_guard([&] {
          CloseHandle(handle);
        });
        BY_HANDLE_FILE_INFORMATION info {};
        return GetFileInformationByHandle(handle, &info) && !bool(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
               bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == directory && (directory || !(info.dwFileAttributes & FILE_ATTRIBUTE_READONLY));
      };
      const auto parent = path.parent_path();
      ULARGE_INTEGER space {};
      return permitted(path, GENERIC_READ | GENERIC_WRITE | DELETE, false) && permitted(parent, FILE_ADD_FILE | FILE_READ_ATTRIBUTES, true) &&
             GetDiskFreeSpaceExW(parent.c_str(), &space, nullptr, nullptr) && space.QuadPart > 0;
    }
#endif

    /** @brief Refuse temporary, unreadable, externally changed or read-only client state. */
    bool durable_trust() {
      if (config::sunshine.flags[config::flag::FRESH_STATE]) {
        return false;
      }
      std::lock_guard lock {client_auth_mutex()};
      std::lock_guard file_lock {http::state_file_mutex()};
      try {
#ifdef _WIN32
        if (!replaceable_state(fs::absolute(config::nvhttp.file_state))) {
          return false;
        }
#endif
        std::fstream file(config::nvhttp.file_state, std::ios::in | std::ios::out);
        if (!file) {
          return false;
        }
        pt::ptree tree;
        pt::read_json(file, tree);
        const pt::ptree empty;
        return tree.count("root") <= 1 && same_client_state(persisted_client_root, std::as_const(tree).get_child("root", empty));
      } catch (const std::exception &) {
        return false;
      }
    }
  }  // namespace

  nlohmann::json instance_state() {
    static const auto generation = uuid_util::uuid_t::generate().string();
    std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
    const auto app = proc::proc.selected_app_id();
    const auto slots = rtsp_stream::observations();
    const auto &apps = proc::proc.get_apps();
    const auto desktop = registered_entry(apps, pairing_entry_e::desktop);
    const auto game = registered_entry(apps, pairing_entry_e::game);
    const bool encrypted = config::stream.lan_encryption_mode == config::ENCRYPTION_MODE_MANDATORY && config::stream.wan_encryption_mode == config::ENCRYPTION_MODE_MANDATORY;
    nlohmann::json result {
      {"status", true},
      {"generation", generation},
      {"httpPort", net::map_port(PORT_HTTP)},
      {"httpsPort", net::map_port(PORT_HTTPS)},
      {"encrypted", encrypted},
      {"desktop", config::stream.require_registered_app && desktop && desktop->id == "7608024"},
      {"game", config::stream.require_registered_app && game && game->id == "1811640719" && launcher_available(*game)},
      {"appId", std::to_string(app)},
      {"appOwner", app ? application_owner : ""},
      {"inputReady", config::input.keyboard && config::input.mouse},
      {"inputInitialized", input::backend_initialized()},
      {"inputsIdle", input::retained_inputs_idle()},
      {"idle", slots.empty() && denbar::session_gate().state() == denbar::admission_state_e::idle},
      {"connected", false},
      {"streams", slots.size()},
    };
    {
      std::lock_guard lock {client_auth_mutex()};
      result["hostId"] = http::unique_id;
      result["mediaSha256"] = media_digest;
    }
    if (slots.size() == 1) {
      const auto &slot = slots.front();
      result["connected"] = slot.connected;
      result["frameSent"] = slot.sent;
      result["runId"] = slot.run;
      result["certificateSha256"] = certificate_sha256(crypto::x509(slot.certificate).get());
    }
    std::lock_guard sessions {map_id_sess_mutex()};
    result["pairingIdle"] = !pairing_window && map_id_sess.empty();
    result["persistent"] = durable_trust();
    return result;
  }

  nlohmann::json get_all_clients() {
    nlohmann::json named_cert_nodes = nlohmann::json::array();
    std::lock_guard lock {client_auth_mutex()};
    for (const auto &named_cert : client_root.named_devices) {
      nlohmann::json named_cert_node;
      named_cert_node["name"] = named_cert.name;
      named_cert_node["uuid"] = named_cert.uuid;
      named_cert_node["enabled"] = named_cert.enabled && !named_cert.revoke_pending;
      named_cert_node["certificateSha256"] = certificate_sha256(crypto::x509(named_cert.cert).get());
      if (named_cert.entry_type) {
        named_cert_node["entryType"] = *named_cert.entry_type;
      }
      if (named_cert.direct_origin) {
        named_cert_node["directDesktopOrigin"] = *named_cert.direct_origin;
      }
      named_cert_nodes.push_back(named_cert_node);
    }

    return named_cert_nodes;
  }

  /**
   * @brief Build the GameStream application list response.
   *
   * @param response HTTP response object to populate.
   * @param request HTTP request data from the client.
   */
  void applist(resp_https_t response, req_https_t request) {
    std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;

    auto g = util::fail_guard([&tree, &response]() {
      write_game_xml(response, tree);
    });

    auto &apps = tree.add_child("root", pt::ptree {});

    const auto identity = request_identity(request);
    if (!identity) {
      apps.put("<xmlattr>.status_code", 401);
      return;
    }
    const auto access = app_access(*identity, true);
    // Moonlight discovers the current entry before deciding whether to launch or resume it.
    if (access.restricted && (!access.app || (access.requires_game_launcher && access.app->id != std::to_string(proc::proc.running()) && !launcher_available(*access.app)))) {
      apps.put("<xmlattr>.status_code", 503);
      apps.put("<xmlattr>.status_message", "Managed application entry unavailable");
      return;
    }
    apps.put("<xmlattr>.status_code", 200);

    for (auto &proc : proc::proc.get_apps()) {
      if (access.restricted && &proc != access.app) {
        continue;
      }
      pt::ptree app;

      app.put("IsHdrSupported"s, video::active_hevc_mode >= 3 ? 1 : 0);
      app.put("AppTitle"s, proc.name);
      app.put("ID", proc.id);

      apps.push_back(std::make_pair("App", app));
    }
  }

  /**
   * @brief Validate launch fields and reserve before audio, display or application changes.
   * @param host_audio Proposed local audio setting.
   * @param args Original query preserving presence and duplicates.
   * @param identity Certificate and name revalidated under the lifecycle mutex.
   * @return Prepared session or HTTP-style status and safe diagnostic.
   */
  std::expected<std::shared_ptr<rtsp_stream::launch_session_t>, std::pair<int, std::string>> admit_launch(bool host_audio, const args_t &args, const request_identity_t &identity) {
    if (mail::man->event<bool>(mail::shutdown)->peek()) {
      return std::unexpected(std::pair {503, std::string("Host is shutting down")});
    }
    const auto profile = denbar::active_profile();
    if (profile) {
      std::array<int, 3> mode {};
      if (args.count("mode") > 1 || args.count("hdrMode") > 1) {
        return std::unexpected(std::pair {400, std::string("Duplicate launch media parameter")});
      }
      if (const auto found = args.find("mode"); found != args.end()) {
        const auto parsed = denbar::parse_launch_mode(found->second);
        if (!parsed) {
          return std::unexpected(std::pair {400, parsed.error()});
        }
        mode = *parsed;
      }
      const auto hdr = denbar::protocol_integer(get_arg(args, "hdrMode", "0"));
      if (!hdr) {
        return std::unexpected(std::pair {400, hdr.error()});
      }
      const auto valid = denbar::validate_launch(*profile, mode[0], mode[1], mode[2], *hdr != 0);
      if (!valid) {
        return std::unexpected(std::pair {400, valid.error()});
      }
    }
    const auto reserved = denbar::session_gate().reserve(get_arg(args, "uniqueid", "paired-client"));
    if (!reserved) {
      return std::unexpected(std::pair {409, reserved.error()});
    }
    auto reservation_guard = util::fail_guard([&] {
      denbar::session_gate().release(*reserved);
    });
    auto lease = std::make_shared<denbar::admission_lease>(denbar::session_gate(), *reserved);
    reservation_guard.disable();
    try {
      auto session = make_launch_session(host_audio, args, identity);
      session->admission = std::move(lease);
      session->profile = profile;
      if (const auto host = denbar::get_host_runtime()) {
        session->run_id = host->begin_run();
        BOOST_LOG(info) << "Denbar runId=" << session->run_id;
      }
      return session;
    } catch (const std::exception &) {
      return std::unexpected(std::pair {400, std::string("Invalid launch parameters")});
    }
  }

  /**
   * @brief Launch the requested application for a GameStream session.
   *
   * @param host_audio Host audio.
   * @param response HTTP response object to populate.
   * @param request HTTP request data from the client.
   */
  void launch(bool &host_audio, resp_https_t response, req_https_t request) {
    std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    bool revert_display_configuration {false};
    auto g = util::fail_guard([&]() {
      if (tree.empty()) {
        BOOST_LOG(error) << EMPTY_PROPERTY_TREE_ERROR_MSG;
      }

      write_game_xml(response, tree);

      if (revert_display_configuration) {
        display_device::revert_configuration();
      }
    });

    auto args = request->parse_query_string();
    if (
      args.find("rikey"s) == std::end(args) ||
      args.find("rikeyid"s) == std::end(args) ||
      args.find("localAudioPlayMode"s) == std::end(args) ||
      args.find("appid"s) == std::end(args)
    ) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing a required launch parameter");

      return;
    }

    const auto requested_app = get_arg(args, "appid");
    const auto identity = request_identity(request);
    if (!identity) {
      tree.put("root.<xmlattr>.status_code", 401);
      tree.put("root.gamesession", 0);
      return;
    }
    const auto access = app_access(*identity, config::stream.require_registered_app || identity->entry.has_value());
    if (access.restricted) {
      const auto parsed = denbar::protocol_integer(requested_app);
      if (!access.app || args.count("appid") != 1 || !parsed || *parsed <= 0 || access.app->id != requested_app) {
        tree.put("root.gamesession", 0);
        tree.put("root.<xmlattr>.status_code", 404);
        tree.put("root.<xmlattr>.status_message", "No matching managed application");
        return;
      }
      if (access.requires_game_launcher && !launcher_available(*access.app)) {
        tree.put("root.gamesession", 0);
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", "Game launcher unavailable");
        return;
      }
    }
    const auto appid = util::from_view(requested_app);

    auto current_appid = proc::proc.running();
    if (current_appid > 0) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "An app is already running on this host");

      return;
    }

    const bool previous_audio = host_audio;
    const bool requested_audio = util::from_view(get_arg(args, "localAudioPlayMode"));
    const auto admitted = admit_launch(requested_audio, args, *identity);
    if (!admitted) {
      tree.put("root.<xmlattr>.status_code", admitted.error().first);
      tree.put("root.<xmlattr>.status_message", admitted.error().second);
      tree.put("root.gamesession", 0);
      return;
    }
    auto launch_session = *admitted;
    auto release_failed = util::fail_guard([&] {
      if (revert_display_configuration) {
        display_device::revert_configuration();
        revert_display_configuration = false;
      }
      host_audio = previous_audio;
      launch_session->admission->release();
    });
    host_audio = requested_audio;

    if (prepare_display(rtsp_stream::session_count() == 0)) {
      // The display should be restored in case something fails as there are no other sessions.
      revert_display_configuration = true;

      // We want to prepare display only if there are no active sessions at
      // the moment. This should be done before probing encoders as it could
      // change the active displays.
      display_device::configure_display(config::video, *launch_session);

      // Probe encoders again before streaming to ensure our chosen
      // encoder matches the active GPU (which could have changed
      // due to hotplugging, driver crash, primary monitor change,
      // or any number of other factors).
      if (video::probe_encoders()) {
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", "Failed to initialize video capture/encoding. Is a display connected and turned on?");
        tree.put("root.gamesession", 0);

        return;
      }
    }

    auto encryption_mode = net::encryption_mode_for_address(request->remote_endpoint().address());
    if (!launch_session->rtsp_cipher && encryption_mode == config::ENCRYPTION_MODE_MANDATORY) {
      BOOST_LOG(error) << "Rejecting client that cannot comply with mandatory encryption requirement"sv;

      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Encryption is mandatory for this host but unsupported by the client");
      tree.put("root.gamesession", 0);

      return;
    }

    if (appid > 0) {
      auto err = proc::proc.execute((int) appid, launch_session);
      if (err) {
        tree.put("root.<xmlattr>.status_code", err);
        tree.put("root.<xmlattr>.status_message", "Failed to start the specified application");
        tree.put("root.gamesession", 0);

        return;
      }
      application_owner = identity->entry ? identity->name : "";
    }

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put(
      "root.sessionUrl0",
      std::format(
        "{}{}:{}",
        launch_session->rtsp_url_scheme,
        net::addr_to_url_escaped_string(request->local_endpoint().address()),
        static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))
      )
    );
    tree.put("root.gamesession", 1);

    if (!rtsp_stream::launch_session_raise(launch_session)) {
      tree.put("root.<xmlattr>.status_code", 409);
      tree.put("root.<xmlattr>.status_message", "Another handshake is pending");
      tree.put("root.gamesession", 0);
      return;
    }
    release_failed.disable();

    // Stream was started successfully, we will revert the config when the app or session terminates
    revert_display_configuration = false;
  }

  /**
   * @brief Resume an existing GameStream session.
   *
   * @param host_audio Host audio.
   * @param response HTTP response object to populate.
   * @param request HTTP request data from the client.
   */
  void resume(bool &host_audio, resp_https_t response, req_https_t request) {
    std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    bool revert_display_configuration = false;
    auto g = util::fail_guard([&]() {
      if (tree.empty()) {
        BOOST_LOG(error) << EMPTY_PROPERTY_TREE_ERROR_MSG;
      }

      write_game_xml(response, tree);
      if (revert_display_configuration) {
        display_device::revert_configuration();
      }
    });

    const auto identity = request_identity(request);
    if (!identity) {
      tree.put("root.<xmlattr>.status_code", 401);
      tree.put("root.resume", 0);
      return;
    }
    const auto current_appid = proc::proc.running();
    if (current_appid == 0) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "No running app to resume");
      return;
    }
    const auto access = app_access(*identity, config::stream.require_registered_app || identity->entry.has_value());
    const auto args = request->parse_query_string();
    const auto wanted = args.find("appid");
    if (access.restricted && (!access.app || proc::proc.client_quit_allowed() || access.app->id != std::to_string(current_appid) || (wanted != args.end() && (args.count("appid") != 1 || wanted->second != access.app->id)))) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Running application does not match the managed entry");
      return;
    }

    if (
      args.find("rikey"s) == std::end(args) ||
      args.find("rikeyid"s) == std::end(args)
    ) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing a required resume parameter");

      return;
    }

    // Newer Moonlight clients send localAudioPlayMode on /resume too,
    // so we should use it if it's present in the args and there are
    // no active sessions we could be interfering with.
    const bool no_active_sessions {rtsp_stream::session_count() == 0};
    const bool previous_audio = host_audio;
    bool requested_audio = host_audio;
    if (no_active_sessions && args.find("localAudioPlayMode"s) != std::end(args)) {
      requested_audio = util::from_view(get_arg(args, "localAudioPlayMode"));
    }
    const auto admitted = admit_launch(requested_audio, args, *identity);
    if (!admitted) {
      tree.put("root.<xmlattr>.status_code", admitted.error().first);
      tree.put("root.<xmlattr>.status_message", admitted.error().second);
      tree.put("root.resume", 0);
      return;
    }
    const auto launch_session = *admitted;
    auto release_failed = util::fail_guard([&] {
      if (revert_display_configuration) {
        display_device::revert_configuration();
        revert_display_configuration = false;
      }
      host_audio = previous_audio;
      launch_session->admission->release();
    });
    host_audio = requested_audio;

    if (prepare_display(no_active_sessions)) {
      revert_display_configuration = true;
      // We want to prepare display only if there are no active sessions at
      // the moment. This should be done before probing encoders as it could
      // change the active displays.
      display_device::configure_display(config::video, *launch_session);

      // Probe encoders again before streaming to ensure our chosen
      // encoder matches the active GPU (which could have changed
      // due to hotplugging, driver crash, primary monitor change,
      // or any number of other factors).
      if (video::probe_encoders()) {
        tree.put("root.resume", 0);
        tree.put("root.<xmlattr>.status_code", 503);
        tree.put("root.<xmlattr>.status_message", "Failed to initialize video capture/encoding. Is a display connected and turned on?");

        return;
      }
    }

    auto encryption_mode = net::encryption_mode_for_address(request->remote_endpoint().address());
    if (!launch_session->rtsp_cipher && encryption_mode == config::ENCRYPTION_MODE_MANDATORY) {
      BOOST_LOG(error) << "Rejecting client that cannot comply with mandatory encryption requirement"sv;

      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Encryption is mandatory for this host but unsupported by the client");
      tree.put("root.gamesession", 0);

      return;
    }

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put(
      "root.sessionUrl0",
      std::format(
        "{}{}:{}",
        launch_session->rtsp_url_scheme,
        net::addr_to_url_escaped_string(request->local_endpoint().address()),
        static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))
      )
    );
    tree.put("root.resume", 1);

    if (!rtsp_stream::launch_session_raise(launch_session)) {
      tree.put("root.<xmlattr>.status_code", 409);
      tree.put("root.<xmlattr>.status_message", "Another handshake is pending");
      tree.put("root.resume", 0);
      return;
    }
    release_failed.disable();
    revert_display_configuration = false;
  }

  /**
   * @brief End the client's stream and apply the running application's quit policy.
   *
   * @param response HTTP response object to populate.
   * @param request HTTP request data from the client.
   */
  void cancel(resp_https_t response, req_https_t request) {
    std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    auto g = util::fail_guard([&tree, &response]() {
      write_game_xml(response, tree);
    });

    const auto identity = request_identity(request);
    if (!identity) {
      tree.put("root.cancel", 0);
      tree.put("root.<xmlattr>.status_code", 401);
      return;
    }
    const auto current_app = proc::proc.running();
    if (current_app && (identity->entry || config::stream.require_registered_app)) {
      const auto access = app_access(*identity, true);
      if (!access.app || access.app->id != std::to_string(current_app)) {
        tree.put("root.cancel", 0);
        tree.put("root.<xmlattr>.status_code", 403);
        return;
      }
    }
    const auto cleanup = denbar::session_gate().begin_cancel();
    if (!cleanup) {
      tree.put("root.cancel", 0);
      tree.put("root.<xmlattr>.status_code", 409);
      return;
    }
    auto release_cleanup = util::fail_guard([&] {
      denbar::session_gate().end_config_update(*cleanup);
    });
    tree.put("root.cancel", 1);
    tree.put("root.<xmlattr>.status_code", 200);

    rtsp_stream::terminate_sessions();

    if (proc::proc.client_quit_allowed() && proc::proc.running() > 0) {
      proc::proc.terminate();
    }

    // The config needs to be reverted regardless of whether "proc::proc.terminate()" was called or not.
    display_device::revert_configuration();
  }

  /**
   * @brief Return an application asset requested by the client.
   *
   * @param response HTTP response object to populate.
   * @param request HTTP request data from the client.
   */
  void appasset(resp_https_t response, req_https_t request) {
    std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
    print_req<SunshineHTTPS>(request);

    auto args = request->parse_query_string();
    const auto identity = request_identity(request);
    if (!identity) {
      write_game_response(response, "", SimpleWeb::StatusCode::client_error_unauthorized);
      return;
    }
    if (identity->entry || config::stream.require_registered_app) {
      const auto access = app_access(*identity, true);
      if (!access.app || args.count("appid") != 1 || args.find("appid")->second != access.app->id) {
        write_game_response(response, "", SimpleWeb::StatusCode::client_error_not_found);
        return;
      }
    }
    auto app_image = proc::proc.get_app_image((int) util::from_view(get_arg(args, "appid")));

    std::ifstream in(app_image, std::ios::binary);
    if (!in) {
      write_game_response(response, "", SimpleWeb::StatusCode::client_error_not_found);
      return;
    }
    write_game_response(response, in, SimpleWeb::StatusCode::success_ok, {{"Content-Type", "image/png"}});
  }

  void setup(const std::string &pkey, const std::string &cert) {
    std::lock_guard lock {client_auth_mutex()};
    conf_intern.pkey = pkey;
    conf_intern.servercert = cert;
    media_digest = certificate_sha256(crypto::x509(cert).get());
  }

  /**
   * @brief Find the stored certificate record for an authenticated TLS peer.
   *
   * @param cert_pem Canonical PEM obtained from the verified TLS peer.
   * @return Matching record while holding the authorization mutex, or null for an unknown identity.
   */
  const named_cert_t *get_client_record(std::string_view cert_pem);

  void start() {
    auto stop_window = util::fail_guard([] {
      stop_pairing_window(std::nullopt);
    });
    platf::set_thread_name("nvhttp");
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);

    auto port_http = net::map_port(PORT_HTTP);
    auto port_https = net::map_port(PORT_HTTPS);
    auto address_family = net::af_from_enum_string(config::sunshine.address_family);

    bool clean_slate = config::sunshine.flags[config::flag::FRESH_STATE];

    if (!clean_slate) {
      load_state();
    }

    auto pkey = file_handler::read_file(config::nvhttp.pkey.c_str());
    auto cert = file_handler::read_file(config::nvhttp.cert.c_str());
    setup(pkey, cert);

    // resume doesn't always get the parameter "localAudioPlayMode"
    // launch will store it in host_audio
    bool host_audio {};

    https_server_t https_server {config::nvhttp.cert, config::nvhttp.pkey};
    http_server_t http_server;

    // Verify certificates after establishing connection
    https_server.verify = [](SSL *ssl) {
      crypto::x509_t x509 {
#if OPENSSL_VERSION_MAJOR >= 3
        SSL_get1_peer_certificate(ssl)
#else
        SSL_get_peer_certificate(ssl)
#endif
      };
      if (!x509) {
        BOOST_LOG(info) << "unknown -- denied"sv;
        return 0;
      }

      int verified = 0;

      auto fg = util::fail_guard([&]() {
        std::array<char, 256> subject_name;

        X509_NAME_oneline(X509_get_subject_name(x509.get()), subject_name.data(), subject_name.size());

        BOOST_LOG(debug) << subject_name.data() << " -- "sv << (verified ? "verified"sv : "denied"sv);
      });

      std::lock_guard lock {client_auth_mutex()};
      auto err_str = verify_client_certificate(x509.get());
      if (err_str) {
        BOOST_LOG(warning) << "SSL Verification error :: "sv << err_str;

        return verified;
      }

      // Check if this client is enabled
      auto pem = crypto::pem(x509);
      const auto *record = get_client_record(pem);
      if (!record || !record->enabled) {
        BOOST_LOG(info) << "Client is disabled -- denied"sv;
        return verified;
      }

      verified = 1;

      return verified;
    };

    https_server.on_verify_failed = write_certificate_denial;

    https_server.default_resource["GET"] = not_found<SunshineHTTPS>;
    https_server.resource["^/serverinfo$"]["GET"] = serverinfo<SunshineHTTPS>;
    https_server.resource["^/pair$"]["GET"] = [](auto resp, auto req) {
      pair<SunshineHTTPS>(resp, req);
    };
    https_server.resource["^/applist$"]["GET"] = applist;
    https_server.resource["^/appasset$"]["GET"] = appasset;
    https_server.resource["^/launch$"]["GET"] = [&host_audio](auto resp, auto req) {
      launch(host_audio, resp, req);
    };
    https_server.resource["^/resume$"]["GET"] = [&host_audio](auto resp, auto req) {
      resume(host_audio, resp, req);
    };
    https_server.resource["^/cancel$"]["GET"] = cancel;

    // Every protected endpoint uses the certificate of its own TLS request and
    // checks revocation again after the handshake. One request per connection
    // ensures the next request cannot bypass the handshake association.
    const auto protect = [&](auto &handler) {
      handler = [callback = std::move(handler), denied = https_server.on_verify_failed](auto response, auto request) {
        if (!request_identity(request)) {
          denied(response, request);
          return;
        }
        callback(response, request);
      };
    };
    for (auto &[path, methods] : https_server.resource) {
      for (auto &[method, handler] : methods) {
        protect(handler);
      }
    }
    for (auto &[method, handler] : https_server.default_resource) {
      protect(handler);
    }

    https_server.config.reuse_address = true;
    https_server.config.address = net::get_bind_address(address_family);
    https_server.config.port = port_https;

    http_server.default_resource["GET"] = not_found<SimpleWeb::HTTP>;
    http_server.resource["^/serverinfo$"]["GET"] = serverinfo<SimpleWeb::HTTP>;
    http_server.resource["^/pair$"]["GET"] = [](auto resp, auto req) {
      pair<SimpleWeb::HTTP>(resp, req);
    };

    http_server.config.reuse_address = true;
    http_server.config.address = net::get_bind_address(address_family);
    http_server.config.port = port_http;

    auto accept_and_run = [&](auto *web_server, denbar::ready_component_e component) {
      denbar::guard_listener([&] {
        std::string name = "nvhttp::" + std::to_string(web_server->config.port);
        platf::set_thread_name(name);
        web_server->start([component, shutdown_event](unsigned short) {
          if (!shutdown_event->peek()) {
            if (const auto host = denbar::get_host_runtime()) {
              host->ready(component);
            }
          }
        });
      },
                             [&] {
                               return shutdown_event->peek();
                             },
                             [&] {
                               if (const auto host = denbar::get_host_runtime()) {
                                 host->startup_failed("GameStream HTTP or HTTPS listener failed");
                               }
                             },
                             [&] {
                               shutdown_event->raise(true);
                             });
    };
    std::jthread ssl;
    std::jthread tcp;
    auto stop_before_join = util::fail_guard([&] {
      shutdown_event->raise(true);
      https_server.stop();
      http_server.stop();
    });
    ssl = std::jthread {accept_and_run, &https_server, denbar::ready_component_e::https};
    tcp = std::jthread {accept_and_run, &http_server, denbar::ready_component_e::http};

    // Wait for any event
    shutdown_event->view();

    https_server.stop();
    http_server.stop();

    ssl.join();
    tcp.join();
  }

  void erase_all_clients() {
    std::lock_guard registry {map_id_sess_mutex()};
    if (pairing_window && (pairing_window->status == "waiting" || pairing_window->status == "pairing")) {
      abort_window_handshake();
      pairing_window->clear_pin();
      pairing_window->status = "failed";
    }
    std::lock_guard lock {client_auth_mutex()};
    client_root = {};
    cert_chain.clear();
    save_state();
  }

  bool unpair_client(const std::string_view uuid) {
    std::string disabled_cert;
    return unpair_client(uuid, disabled_cert);
  }

  bool unpair_client(const std::string_view uuid, std::string &disabled_cert) {
    std::lock_guard lock {client_auth_mutex()};
    disabled_cert.clear();
    bool found = false;
    for (auto &client : client_root.named_devices) {
      if (client.uuid == uuid) {
        disabled_cert = client.cert;
        client.enabled = false;
        client.revoke_pending = true;
        found = true;
      }
    }
    if (!found) {
      return false;
    }
    rebuild_client_cert_chain();
    if (!config::sunshine.flags[config::flag::FRESH_STATE] && !save_state(std::nullopt, uuid)) {
      // A disabled entry denies new connections and gives the operator a UUID to retry.
      return false;
    }
    std::erase_if(client_root.named_devices, [uuid](const named_cert_t &client) {
      return client.uuid == uuid;
    });
    return true;
  }

  bool set_client_enabled(const std::string_view uuid, bool enabled) {
    std::lock_guard lock {client_auth_mutex()};
    for (auto &named_cert : client_root.named_devices) {
      if (named_cert.uuid == uuid) {
        if (enabled && (named_cert.revoke_pending || !valid_client_entry(named_cert))) {
          return false;
        }
        named_cert.enabled = enabled;
        rebuild_client_cert_chain();
        save_state();
        return true;
      }
    }
    return false;
  }

  /**
   * @brief Get cert by UUID.
   */
  std::string get_cert_by_uuid(const std::string_view uuid) {
    std::lock_guard lock {client_auth_mutex()};
    for (const auto &named_cert : client_root.named_devices) {
      if (named_cert.uuid == uuid) {
        return named_cert.cert;
      }
    }
    return {};
  }

  const named_cert_t *get_client_record(const std::string_view cert_pem) {
    const client_t &client = client_root;
    for (const auto &named_cert : client.named_devices) {
      if (named_cert.cert == cert_pem) {
        return &named_cert;
      }
    }
    return nullptr;
  }

  std::optional<request_identity_t> request_identity(const std::shared_ptr<identity_request_t> &request) {
    std::string pem;
    {
      std::lock_guard lock(request_identity_mutex);
      const auto found = request_certificates.find(request);
      if (found == request_certificates.end()) {
        return std::nullopt;
      }
      pem = found->second;
    }
    auto certificate = crypto::x509(pem);
    if (!certificate) {
      return std::nullopt;
    }
    std::lock_guard lock(client_auth_mutex());
    if (verify_client_certificate(certificate.get())) {
      return std::nullopt;
    }
    const auto *record = get_client_record(pem);
    if (!record || !record->enabled || !valid_client_entry(*record)) {
      return std::nullopt;
    }
    std::optional<pairing_entry_e> entry;
    if (record->entry_type) {
      entry = *record->entry_type == "desktop" ? pairing_entry_e::desktop : pairing_entry_e::game;
    }
    return request_identity_t {std::move(pem), record->name, entry};
  }

#ifdef SUNSHINE_TESTS
  namespace test_support {
    void use_synthetic_display(bool enabled) {
      synthetic_display.store(enabled);
    }

    std::unique_ptr<SimpleWeb::ServerBase<SunshineHTTPS>> make_https_server(
      const std::string &certificate_file,
      const std::string &private_key_file,
      std::shared_ptr<SimpleWeb::ScopeRunner> &handler_scope,
      bool client_authentication
    ) {
      /**
       * @brief Expose the production HTTPS handler scope to lifetime regression tests.
       */
      class test_https_server_t: public SunshineHTTPSServer {
      public:
        using SunshineHTTPSServer::handler_runner;
        using SunshineHTTPSServer::SunshineHTTPSServer;
      };

      auto server = std::make_unique<test_https_server_t>(certificate_file, private_key_file);
      handler_scope = server->handler_runner;
      if (client_authentication) {
        server->verify = [](SSL *ssl) {
          crypto::x509_t certificate {SSL_get1_peer_certificate(ssl)};
          if (!certificate) {
            return 0;
          }
          std::lock_guard lock(client_auth_mutex());
          return verify_client_certificate(certificate.get()) == nullptr ? 1 : 0;
        };
        server->on_verify_failed = [](auto response, auto request) {
          if (request->path == "/serverinfo"sv || request->path == "/applist"sv) {
            write_certificate_denial(response, request);
            return;
          }
          response->close_connection_after_response = true;
          response->write(SimpleWeb::StatusCode::client_error_unauthorized, "Unauthorized");
        };
        server->resource["^/identity$"]["GET"] = [](auto response, auto request) {
          response->close_connection_after_response = true;
          std::lock_guard lifecycle(denbar::session_lifecycle_mutex());
          const auto identity = request_identity(request);
          if (!identity) {
            response->write(SimpleWeb::StatusCode::client_error_unauthorized, "Unauthorized");
          } else {
            response->write(identity->name);
          }
        };
        const auto host_audio = std::make_shared<bool>(false);
        server->resource["^/applist$"]["GET"] = applist;
        server->resource["^/launch$"]["GET"] = [host_audio](auto response, auto request) {
          launch(*host_audio, response, request);
        };
        server->resource["^/resume$"]["GET"] = [host_audio](auto response, auto request) {
          resume(*host_audio, response, request);
        };
        server->resource["^/cancel$"]["GET"] = cancel;
      }
      return server;
    }

    void pair_http(
      std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Response> response,
      std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Request> request
    ) {
      pair<SimpleWeb::HTTP>(std::move(response), std::move(request));
    }

    void reset_client_state() {
      std::lock_guard lock {client_auth_mutex()};
      client_root = {};
      persisted_client_root.clear();
      cert_chain.clear();
    }

    bool window_holds_pin() {
      std::lock_guard lock {map_id_sess_mutex()};
      return pairing_window && !pairing_window->pin.empty();
    }

    bool window_owns_timer() {
      std::lock_guard lock {map_id_sess_mutex()};
      return window_timer().joinable();
    }

    std::string add_client(const std::string &name, std::string cert, bool enabled) {
      auto uuid = add_authorized_client(name, std::move(cert));
      if (!uuid.empty() && !enabled) {
        set_client_enabled(uuid, false);
      }
      return uuid;
    }

    bool duplicate_client(const std::string_view uuid) {
      std::lock_guard lock {client_auth_mutex()};
      const auto client_it = std::ranges::find(client_root.named_devices, uuid, &named_cert_t::uuid);
      if (client_it == client_root.named_devices.end()) {
        return false;
      }

      auto duplicate = *client_it;
      duplicate.uuid = uuid_util::uuid_t::generate().string();
      client_root.named_devices.emplace_back(std::move(duplicate));
      rebuild_client_cert_chain();
      save_state();
      return true;
    }

    bool authorize_client_certificate(const std::string_view cert) {
      auto certificate = crypto::x509(cert);
      if (!certificate) {
        return false;
      }

      std::lock_guard lock {client_auth_mutex()};
      return verify_client_certificate(certificate.get()) == nullptr;
    }

    bool complete_pairing(const std::string_view pairing_id, const bool success) {
      std::scoped_lock lock {map_id_sess_mutex()};
      const auto sess_it = std::ranges::find_if(map_id_sess, [&](const auto &entry) {
        return entry.second.async_insert_pin.id == pairing_id;
      });
      if (sess_it == map_id_sess.end()) {
        return false;
      }

      nvhttp::complete_pairing(sess_it->second, success);
      map_id_sess.erase(sess_it);
      return true;
    }

    void reload_client_state() {
      load_state();
    }
  }  // namespace test_support
#endif
}  // namespace nvhttp

/**
 * @file src/denbar/instance/local_media_client.h
 * @brief Restricted loopback management operations for a single lease.
 */
#pragma once

// local includes
#include "protocol.h"

namespace denbar::instance {
  /** @brief A completed HTTP exchange. Transport failures throw before a reply exists. */
  struct reply_t {
    int status;  ///< HTTP status, independent of the JSON result.
    json body;  ///< Parsed response object.
  };

  /** @brief Isolate the authenticated transport so tests can count mutations without a desktop. */
  using request_t = std::function<reply_t(const std::string &, const std::string &, const json &, const std::string &)>;

  /** @brief Build a pinned transport with no configurable host, redirects, proxies or retries. */
  request_t loopback(std::string pin, const std::string &username, const std::string &password);

#ifdef SUNSHINE_TESTS
  /** @brief Point the production TLS verifier at a private ephemeral test port on loopback. */
  request_t test_loopback(std::string pin, const std::string &username, const std::string &password, unsigned short port);
#endif

  /** @brief Constrain the instance to individual pairing, inspection and cleanup operations. */
  class local_media_client_t {
  public:
    /** @brief Use the pinned client or an isolated test transport. */
    explicit local_media_client_t(request_t request);

    /** @brief Read the authenticated local stream and input observations. */
    json observe() const;
    /** @brief Require a successful, well-formed list before examining client ownership. */
    json clients() const;
    /** @brief Query the original lease without altering its deadline. */
    reply_t window(const std::string &session) const;
    /** @brief Fetch CSRF first, then calculate and commit the final TTL just before dispatch. */
    reply_t open(const std::string &session, const std::string &address, const std::string &pin, const std::string &role, const std::function<int()> &commit_ttl) const;
    /** @brief Close one window without deleting an unrelated identity. */
    reply_t close(const std::string &session) const;
    /** @brief Revoke exactly one verified UUID. */
    bool unpair(const std::string &uuid) const;
    /** @brief End the application only after the caller has proved ownership and no save requirement. */
    bool close_app() const;

  private:
    request_t request_;  ///< Credential-bearing transport, never exposed outside this client.
    /** @brief Acquire a fresh header token for the next mutation. */
    std::string csrf() const;
  };
}  // namespace denbar::instance

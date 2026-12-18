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
    std::optional<std::int64_t> observed_expiry {};  ///< Optional shorter local UTC observation, never a management request field.
  };

  /** @brief Isolate the authenticated transport so tests can count mutations without a desktop. */
  using request_t = std::function<reply_t(const std::string &, const std::string &, const json &, const std::string &)>;

  /**
   * @brief Build a pinned transport with no configurable host, redirects, proxies or retries.
   *
   * @param pin Expected management leaf DER SHA-256 digest.
   * @param username Local management account.
   * @param password Local credential sent only after leaf verification.
   * @return A request function restricted to the management loopback endpoint.
   */
  request_t loopback(std::string pin, const std::string &username, const std::string &password);

#ifdef SUNSHINE_TESTS
  /**
   * @brief Point the production TLS verifier at a private ephemeral test port on loopback.
   *
   * @param pin Expected test leaf DER SHA-256 digest.
   * @param username Test account name.
   * @param password Test account credential.
   * @param port Isolated test server port.
   * @return A loopback transport with production certificate checks.
   */
  request_t test_loopback(std::string pin, const std::string &username, const std::string &password, unsigned short port);
#endif

  /** @brief Constrain the instance to individual pairing, inspection and cleanup operations. */
  class local_media_client_t {
  public:
    /**
     * @brief Use the pinned client or an isolated test transport.
     *
     * @param request Authenticated transport for this media process.
     */
    explicit local_media_client_t(request_t request);

    /**
     * @brief Read the authenticated local stream and input observations.
     *
     * @return A successful media status snapshot.
     */
    json observe() const;
    /**
     * @brief Require a successful, well-formed list before examining client ownership.
     *
     * @return The named certificate array, including disabled records.
     */
    json clients() const;
    /**
     * @brief Query the original lease without altering its deadline.
     *
     * @param session Original session ULID.
     * @return The window status response for that session.
     */
    reply_t window(const std::string &session) const;
    /**
     * @brief Fetch CSRF first, then calculate and commit the final TTL just before dispatch.
     *
     * @param session Original session ULID.
     * @param address Enrolled IPv4 source as observed by the host.
     * @param pin Four digits for this pairing exchange.
     * @param role Explicit desktop or game entry type.
     * @param commit_ttl Persist the deadline and return the remaining whole seconds.
     * @return The single POST response, without transport retries.
     */
    reply_t open(const std::string &session, const std::string &address, const std::string &pin, const std::string &role, const std::function<int()> &commit_ttl) const;
    /**
     * @brief Close one window without deleting an unrelated identity.
     *
     * @param session Original session ULID.
     * @return The scoped DELETE response, independent of client revocation.
     */
    reply_t close(const std::string &session) const;
    /**
     * @brief Revoke exactly one verified UUID.
     *
     * @param uuid Media client identity verified against the original lease.
     * @return True only for an explicit successful revocation response.
     */
    bool unpair(const std::string &uuid) const;
    /**
     * @brief End the application only after the caller has proved ownership and no save requirement.
     *
     * @return True only for an explicit successful close response.
     */
    bool close_app() const;

  private:
    request_t request_;  ///< Credential-bearing transport, never exposed outside this client.
    /**
     * @brief Acquire a fresh header token for the next mutation.
     *
     * @return A validated, nonempty CSRF token.
     */
    std::string csrf() const;
  };
}  // namespace denbar::instance

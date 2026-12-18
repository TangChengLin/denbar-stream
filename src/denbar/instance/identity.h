/**
 * @file src/denbar/instance/identity.h
 * @brief An instance-only role and the TLS context loaded from its own credential set.
 */
#pragma once

// standard includes
#include <filesystem>
#include <memory>
#include <string>

// lib includes
#include <boost/asio/ssl/context.hpp>

namespace denbar::instance {
  /** @brief A single enrollment, retained unchanged for all reconnects of this process. */
  struct identity_t {
    std::string asset;  ///< Exact common name of the host leaf.
    std::string address;  ///< Registered host IPv4 address.
    std::string game;  ///< Entry named in this role.
    std::string host;  ///< TLS peer name, independent of the transport endpoint.
    std::string port;  ///< Gateway service port.
    std::string authority;  ///< Original WebSocket authority including an explicit port if supplied.
    std::shared_ptr<boost::asio::ssl::context> tls;  ///< Verified credential snapshot without references to the files.
    std::string host_digest;  ///< SHA-256 of the host leaf DER, bound to this simulation enrollment.
    std::string root_digest;  ///< SHA-256 of the gateway trust anchor DER.
  };

  /**
   * @brief Validate the instance role and client identity without opening a socket.
   *
   * @param role_path Path to this instance's local role document.
   * @return The validated enrollment. Missing, unsafe or mismatched inputs throw.
   */
  identity_t load_identity(const std::filesystem::path &role_path);
}  // namespace denbar::instance

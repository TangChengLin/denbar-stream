/**
 * @file src/denbar/instance/identity.cpp
 * @brief Load the role-relative host chain, key and gateway trust root exactly once.
 */
// local includes
#include "identity.h"

#include "windows_probe.h"

// standard includes
#include <array>
#include <fstream>
#include <stdexcept>

// lib includes
#include <boost/asio/buffer.hpp>
#include <openssl/pem.h>
#include <openssl/x509v3.h>
#include <windows.h>

namespace denbar::instance {
  namespace {
    namespace fs = std::filesystem;
    namespace asio = boost::asio;

    /** @brief Reject an invalid identity without including credential data in the exception. */
    void require_identity(bool ok) {
      if (!ok) {
        throw std::invalid_argument("invalid instance identity");
      }
    }

    /** @brief Read one required role string with no control characters or surrounding whitespace. */
    std::string field(const json &record, const char *name) {
      const auto value = record.at(name).get<std::string>();
      require_identity(!value.empty() && value.front() != ' ' && value.back() != ' ' && value.find_first_of("\0\r\n\t", 0, 4) == value.npos);
      return value;
    }

    /** @brief Read a bounded local file without crossing a reparse point or accepting an alternate data stream. */
    std::string credential(const fs::path &directory, const std::string &relative) {
      const fs::path path(std::u8string(relative.begin(), relative.end()));
      require_identity(!path.has_root_path() && relative.find(':') == relative.npos);
      auto current = directory;
      for (const auto &part : path) {
        require_identity(!part.empty() && !part.native().ends_with(L'.') && !part.native().ends_with(L' '));
        current /= part;
        const auto attributes = GetFileAttributesW(current.c_str());
        require_identity(attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT));
      }
      require_identity(fs::is_regular_file(current));
      const auto size = fs::file_size(current);
      require_identity(size && size <= 65536);
      std::ifstream input(current, std::ios::binary);
      std::string bytes(size, '\0');
      require_identity(input.read(bytes.data(), static_cast<std::streamsize>(size)) && input.peek() == EOF);
      return bytes;
    }

    /** @brief Bind the public DER identity without retaining the credential files in the journal. */
    std::string digest(X509 *certificate) {
      std::array<unsigned char, 32> bytes {};
      unsigned int size {};
      require_identity(X509_digest(certificate, EVP_sha256(), bytes.data(), &size) == 1 && size == bytes.size());
      constexpr char alphabet[] = "0123456789abcdef";
      std::string result;
      for (const auto value : bytes) {
        result += alphabet[value >> 4];
        result += alphabet[value & 15];
      }
      return result;
    }

    /** @brief Verify a currently valid CA certificate before installing it as the sole gateway trust root. */
    std::string install_root(asio::ssl::context &tls, const std::string &bytes) {
      std::unique_ptr<BIO, decltype(&BIO_free)> buffer(BIO_new_mem_buf(bytes.data(), static_cast<int>(bytes.size())), BIO_free);
      require_identity(bool(buffer));
      std::unique_ptr<X509, decltype(&X509_free)> root(PEM_read_bio_X509(buffer.get(), nullptr, nullptr, nullptr), X509_free);
      require_identity(root && X509_check_ca(root.get()) > 0 && X509_cmp_current_time(X509_get0_notBefore(root.get())) < 0 && X509_cmp_current_time(X509_get0_notAfter(root.get())) > 0 && X509_STORE_add_cert(SSL_CTX_get_cert_store(tls.native_handle()), root.get()) == 1);
      return digest(root.get());
    }

    /** @brief Match the leaf's single common name by length and value, without wildcard or case folding. */
    void check_host(SSL_CTX *context, const std::string &asset) {
      auto *leaf = SSL_CTX_get0_certificate(context);
      require_identity(leaf && SSL_CTX_check_private_key(context) == 1 && X509_check_ca(leaf) == 0 && X509_cmp_current_time(X509_get0_notBefore(leaf)) < 0 && X509_cmp_current_time(X509_get0_notAfter(leaf)) > 0 && X509_check_purpose(leaf, X509_PURPOSE_SSL_CLIENT, 0) == 1 && X509_get_extended_key_usage(leaf) == XKU_SSL_CLIENT);
      auto *subject = X509_get_subject_name(leaf);
      const auto index = X509_NAME_get_index_by_NID(subject, NID_commonName, -1);
      require_identity(index >= 0 && X509_NAME_get_index_by_NID(subject, NID_commonName, index) < 0);
      auto *cn = X509_NAME_ENTRY_get_data(X509_NAME_get_entry(subject, index));
      unsigned char *raw = nullptr;
      const int length = ASN1_STRING_to_UTF8(&raw, cn);
      const auto release = [](unsigned char *value) {
        OPENSSL_free(value);
      };
      const std::unique_ptr<unsigned char, decltype(release)> utf8(raw, release);
      require_identity(length > 0 && std::string_view(reinterpret_cast<const char *>(utf8.get()), static_cast<std::size_t>(length)) == asset);
    }
  }  // namespace

  identity_t load_identity(const std::filesystem::path &role_path) {
    const auto role = read_json(role_path);
    const auto &host = role.at("host");
    require_identity(role.is_object() && role.size() == 4 && host.is_object() && host.size() == 4 && role.at("gateway").size() == 1);
    auto [name, port] = gateway(role);
#ifdef DENBAR_TEST_PEER
    require_identity(name == "localhost" || name == "127.0.0.1");
#endif
    const auto url = field(role.at("gateway"), "instanceUrl");
    auto tls = std::make_shared<asio::ssl::context>(asio::ssl::context::tls_client);
    identity_t identity {field(host, "assetId"), field(host, "privateIp"), field(role, "gameCode"), name, port, url.substr(6, url.find('/', 6) - 6), tls, {}, {}};
    require_identity(unicast(identity.address) && !identity.address.starts_with("127."));
    tls->set_verify_mode(asio::ssl::verify_peer);
    tls->set_password_callback([](std::size_t, asio::ssl::context::password_purpose) {
      return std::string {};
    });
    require_identity(SSL_CTX_set_min_proto_version(tls->native_handle(), TLS1_2_VERSION) == 1);
    const auto base = role_path.parent_path();
    identity.root_digest = install_root(*tls, credential(base, field(role, "rootCertificate")));
    tls->use_certificate_chain(asio::buffer(credential(base, field(host, "certificate"))));
    auto key = credential(base, field(host, "privateKey"));
    const auto cleanse = [&](char *data) {
      OPENSSL_cleanse(data, key.size());
    };
    const std::unique_ptr<char, decltype(cleanse)> wipe(key.data(), cleanse);
    tls->use_private_key(asio::buffer(key), asio::ssl::context::pem);
    check_host(tls->native_handle(), identity.asset);
    identity.host_digest = digest(SSL_CTX_get0_certificate(tls->native_handle()));
    return identity;
  }
}  // namespace denbar::instance

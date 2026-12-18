/**
 * @file src/denbar/instance/gateway.cpp
 * @brief Bound TLS, WebSocket and heartbeat waits to the lifetime of one gateway connection.
 */
// local includes
#include "gateway.h"

// standard includes
#include <chrono>
#include <deque>
#include <future>

// lib includes
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/use_future.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>

namespace denbar::instance {
  namespace {
    using namespace std::chrono_literals;
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    using tcp = asio::ip::tcp;  ///< The instance never binds a listening socket.

    /** @brief Pump the connection's single event loop until completion or the local deadline. */
    template<class T>
    T finish(asio::io_context &io, std::future<T> operation, std::stop_token stop) {
      const auto expires = std::chrono::steady_clock::now() + 4s;
      while (operation.wait_for(0s) != std::future_status::ready) {
        if (stop.stop_requested() || std::chrono::steady_clock::now() >= expires) {
          throw std::runtime_error("gateway timeout");
        }
        io.restart();
        io.run_one_for(25ms);
      }
      return operation.get();
    }
  }  // namespace

  void serve(const connection_t &connection, command_journal_t &journal, std::stop_token stop, bool &registered) {
    asio::io_context io;
    asio::ssl::context context(asio::ssl::context::tls_client);
    context.set_verify_mode(asio::ssl::verify_peer);
    if (SSL_CTX_set_min_proto_version(context.native_handle(), TLS1_2_VERSION) != 1) {
      throw std::runtime_error("instance TLS unavailable");
    }
    context.load_verify_file((connection.directory / "gateway-ca.pem").string());
    context.use_certificate_chain_file((connection.directory / "host.pem").string());
    context.use_private_key_file((connection.directory / "host-key.pem").string(), asio::ssl::context::pem);
    tcp::resolver resolver(io);
    beast::flat_buffer input(65536);
    beast::websocket::stream<asio::ssl::stream<tcp::socket>> socket(io, context);
    auto &tls = socket.next_layer();
    tls.set_verify_callback(asio::ssl::host_name_verification(connection.host));
    if (SSL_set_tlsext_host_name(tls.native_handle(), connection.host.c_str()) != 1) {
      throw std::runtime_error("missing gateway identity");
    }
    const auto endpoints = finish(io, resolver.async_resolve(connection.host, connection.port, asio::use_future), stop);
    finish(io, asio::async_connect(tls.next_layer(), endpoints, asio::use_future), stop);
    finish(io, tls.async_handshake(asio::ssl::stream_base::client, asio::use_future), stop);
    socket.read_message_max(65536);
    socket.text(true);
    finish(io, socket.async_handshake(connection.host + ":" + connection.port, "/ws/instance", asio::use_future), stop);
    const auto send = [&](const json &frame) {
      auto text = frame.dump();
      if (text.size() > 65536) {
        throw std::runtime_error("oversized instance frame");
      }
      finish(io, socket.async_write(asio::buffer(text), asio::use_future), stop);
    };

    channel_t channel;
    send(channel.hello(connection.inventory, journal.last_completed()));
    const auto start = std::chrono::steady_clock::now();
    std::optional<bool> checked;
    std::deque<pending_command_t> pending;
    std::future<json> active;
    auto read = socket.async_read(input, asio::use_future);
    while (!stop.stop_requested()) {
      io.restart();
      io.run_one_for(20ms);
      if (read.wait_for(0s) == std::future_status::ready) {
        read.get();
        if (!socket.got_text()) {
          throw std::invalid_argument("binary instance frame");
        }
        const auto frame = inbound(beast::buffers_to_string(input.data()));
        input.consume(input.size());
        if (frame.contains("re")) {
          channel.reply(frame);
          registered = channel.ready();
        } else {
          if (!channel.ready()) {
            throw std::invalid_argument("command before registration");
          }
          // Bound retained request bodies. Excess deliveries must be retried on a fresh connection.
          if (pending.size() >= 16) {
            throw std::runtime_error("instance command backlog");
          }
          pending.emplace_back(journal.accept(frame, [&](const json &receipt) {
            send(envelope("cmd.ack", receipt));
          },
                                              [&connection, frame](bool reconcile) {
                                                return connection.execute(frame, reconcile);
                                              }));
        }
        read = socket.async_read(input, asio::use_future);
      }
      if (active.valid() && active.wait_for(0s) == std::future_status::ready) {
        send(envelope("cmd.result", active.get()));
      }
      if (!active.valid() && !pending.empty()) {
        // Never touch the WebSocket from a policy worker. Only one task can mutate the lease at a time.
        active = std::async(std::launch::async, std::move(pending.front()));
        pending.pop_front();
      }
      const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
      for (const auto &frame : channel.tick(elapsed, connection.health())) {
        send(frame);
      }
      if (channel.ready()) {
        const bool ok = connection.check();
        if (checked != ok) {
          send(envelope("event", {{"kind", ok ? "SELF_CHECK_PASSED" : "SELF_CHECK_FAILED"}}));
          checked = ok;
        }
      }
    }
  }
}  // namespace denbar::instance

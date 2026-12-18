/**
 * @file src/denbar/instance/lease.h
 * @brief Single-tenant lease policy. The experimental authority is an in-process interface only.
 */
#pragma once

// local includes
#include "../launcher/game.h"
#include "local_media_client.h"

namespace denbar::instance {
  /** @brief Locally approved identities and fresh physical checks, never supplied by the box. */
  struct host_t {
    std::string asset;  ///< Signaling asset bound to the mTLS identity.
    std::string boot;  ///< Current instance startup marker.
    std::string host;  ///< Media server identity.
    std::string address;  ///< Actual media IPv4.
    std::string certificate;  ///< Registered public media leaf digest.
    std::string source;  ///< Trusted fixed IPv4 observed for this box.
    std::string tester;  ///< Pseudonymous single-user enrollment.
    std::string desktop;  ///< Installed desktop catalog version.
    std::string game;  ///< Verified game version, empty for desktop-only deployments.
    bool captured {};  ///< Active ordinary user's desktop produced a frame.
    bool media_running {};  ///< Active console media executable verified.
    bool input_ready {};  ///< Input self-check passed.
    bool telemetry {};  ///< Current real GPU telemetry.
    bool clean {};  ///< No unknown files, outstanding save or unrelated processes.
    unsigned http_port {};  ///< Enrolled GameStream discovery port, zero when unknown.
    unsigned https_port {};  ///< Enrolled GameStream certificate port, zero when unknown.

    /**
     * @brief Bind both media endpoints to a protected local inventory independently of the management port.
     * @param settings Local registration. Missing or ambiguous ports make the host ineligible.
     */
    void enroll_ports(const json &settings);

    /** @brief Check strict integer equality against the media process serving this host. */
    bool matches_ports(const json &media) const;
  };

  /** @brief Local normalized result of an approved context lookup, with no wire encoding. */
  struct context_t {
    std::string command;  ///< Original command ID.
    std::string session;  ///< ULID shared by all three components.
    std::string lease;  ///< Authority's exclusive lease.
    std::string boot;  ///< Bound instance generation.
    std::string asset;  ///< Assigned asset.
    std::string host;  ///< Assigned media identity.
    std::string tester;  ///< Enrolled test subject.
    std::string source;  ///< Expected peer address.
    std::string client;  ///< Pre-enrolled client DER fingerprint.
    std::string game;  ///< Business entry.
    std::string role;  ///< Explicit authorization role.
    std::string app;  ///< Registered GameStream ID.
    std::string version;  ///< Required installation.
    std::int64_t expires {};  ///< Absolute UTC authorization deadline in milliseconds.
    int limit {};  ///< Authority's maximum window in seconds.
  };

  /** @brief Non-secret reference passed between the controller and the local authority double. */
  struct binding_t {
    std::string command;  ///< Original preparation.
    std::string session;  ///< Original session.
    std::string lease;  ///< Original grant.
    std::string boot;  ///< Original host epoch.
    std::string role;  ///< Verified local entry.
    std::string uuid;  ///< Paired identity when known.
    std::int64_t deadline {};  ///< Conservative UTC deadline.
  };

  /** @brief Independent cleanup observations. Empty values mean no proof. */
  struct cleanup_t {
    std::optional<bool> window_closed;  ///< Original pairing window gone.
    std::optional<bool> revoked;  ///< Original UUID absent and old certificate refused.
    std::optional<bool> stream_stopped;  ///< No active or pending transport.
    std::optional<bool> inputs_idle;  ///< Retained controllers actually destroyed.
    std::optional<bool> entry_closed;  ///< No application still running.
    std::optional<bool> clean;  ///< No unclassified residual data.
    std::optional<bool> save_required;  ///< Explicit no-save decision required.
    /** @brief Require all evidence, including an explicit negative save decision. */
    bool complete() const;
  };

  /** @brief No JSON schema or network action is implied by this test seam. */
  struct lab_t {
    bool negotiated {};  ///< Explicit capability on the current isolated connection.
    std::function<bool(const host_t &, const json &)> evidence;  ///< Confirm current media and boot.
    std::function<context_t(const std::string &, const std::string &)> context;  ///< Resolve by original command and session.
    std::function<bool(const binding_t &, std::string_view)> report;  ///< Confirm window_open or authorized.
    std::function<void(const json &)> event;  ///< Publish v1 events with a local evidence source.
    std::function<std::optional<bool>(const binding_t &)> save_required;  ///< Null for unknown ownership or unknown save requirement.
    std::function<bool(const binding_t &)> denied;  ///< Independent evidence that the former client was refused.
    std::function<bool(const binding_t &, const cleanup_t &)> cleanup;  ///< Confirm itemized cleanup for the recheck lifecycle.
    std::function<bool(const binding_t &, const cleanup_t &)> manual_review;  ///< Local D1 review of cleanup, with no route back to dispatch.

    /** @brief Require exactly one agreed cleanup path before opening a window. */
    bool capable() const {
      return negotiated && evidence && context && report && event && save_required && denied && (bool(cleanup) != bool(manual_review));
    }
  };

  /** @brief Serialized policy worker. Every effect follows a durable ownership checkpoint. */
  class lease_t {
  public:
    /** @brief Bind approved local resources without starting a new pairing window. */
    lease_t(command_journal_t &journal, local_media_client_t &media, lab_t &authority, std::function<host_t()> probe, std::function<std::int64_t()> now = utc_ms);
    /** @brief Bind one trusted local process broker for an isolated game build. */
    void attach_game(game_port_t &port);
    /** @brief Submit a current host observation on registration, reconnection or a change in eligibility. */
    bool announce();

    /** @brief Quarantine and all outstanding cleanup states preclude a new lease. */
    bool available() const {
      return !blocked_ && state_.is_null();
    }

    /** @brief Forget negotiated capability and freeze any outstanding invitation on loss of signaling. */
    void disconnected();
    /** @brief Execute a validated command after its durable receipt. An empty reason indicates success. */
    std::string execute(const json &message, bool replay);
    /** @brief Reconcile after restart or reconnect, never assuming the previous process survived. */
    bool reconcile();
    /** @brief Recheck paired identity and current transport, emitting only ordered, proven events. */
    bool poll();
    /** @brief Resume frozen cleanup for the original lease and UUID, with no new application launch. */
    bool retry_cleanup();
    /** @brief Accept an explicit one-time post-cleanup request for this boot, lease and tester. */
    bool recheck(const std::string &session, const std::string &lease, const std::string &boot, const std::string &tester);

  private:
    command_journal_t &journal_;  ///< Sole durable owner.
    local_media_client_t &media_;  ///< Restricted pinned client.
    lab_t &authority_;  ///< Current negotiated authority or unavailable.
    std::function<host_t()> probe_;  ///< Refresh trusted host observations.
    std::function<std::int64_t()> now_;  ///< UTC time, injectable for tests.
    json state_;  ///< Only the explicitly selected public lease fields.
    bool blocked_ {};  ///< Sticky quarantine on ambiguous ownership or persistence failure.
    game_port_t *games_ {};  ///< No game capability exists in the desktop-only service.

    /** @brief Persist a unique generation before authorizing a single launcher. */
    bool arm_game();
    /** @brief Follow the true process and close dispatch on exit or unrecognized identity. */
    bool poll_game();
    /** @brief Cancel any unconsumed permit. Allow graceful stop only after no-save evidence. */
    bool freeze_game(bool stop);

    /** @brief Validate installation, lease, source and deadlines before the one permitted POST. */
    std::string prepare(const json &payload, std::int64_t issued);
    /** @brief Return correlation data without exposing a PIN or certificate. */
    binding_t binding() const;
    /** @brief Persist the current checkpoint, blocking dispatch if it cannot be saved. */
    void save(std::string_view phase);
    /** @brief Freeze before resolving the window/authorization race. */
    bool revoke();
    /** @brief Never allow another lifecycle to inherit an outstanding invitation or cleanup. */
    bool same_lifecycle() const;
    /** @brief Verify a stable host and empty managed state before accepting work. */
    bool idle(const host_t &host, const json &media) const;
    /** @brief Emit a media event only for the bound run and session. */
    void event(const std::string &kind, const std::string &source);
  };
}  // namespace denbar::instance

/**
 * @file src/denbar/instance/lease.cpp
 * @brief One-shot window admission, certificate reconciliation, and fail-closed recycling.
 */
// local includes
#include "lease.h"

// standard includes
#include <algorithm>
#include <stdexcept>

namespace denbar::instance {
  desktop_queries_t::desktop_queries_t(std::string command, std::string session):
      request_ {{}, std::move(command), std::move(session)} {
    if (!ulid(request_.command) || !ulid(request_.session)) {
      throw std::invalid_argument("invalid desktop query");
    }
  }

  std::optional<desktop_query_t> desktop_queries_t::due(std::int64_t elapsed) {
    if (closed_ || elapsed < next_ || elapsed > INT64_MAX - 1000) {
      return std::nullopt;
    }
    request_.id = new_id();
    next_ = elapsed + 1000;
    return request_;
  }

  bool desktop_queries_t::accept(std::string_view reference) {
    if (closed_ || request_.id.empty() || request_.id != reference) {
      return false;
    }
    request_.id.clear();
    return true;
  }

  void desktop_queries_t::close() {
    closed_ = true;
    request_.id.clear();
  }

  void host_t::enroll_ports(const json &settings) {
    const auto port = [&](const char *field) {
      const auto found = settings.find(field);
      return found != settings.end() && found->is_number_integer() && *found > 0 && *found <= 65535 ? found->get<unsigned>() : 0u;
    };
    http_port = port("httpPort");
    https_port = port("httpsPort");
    if (!http_port || !https_port || http_port == https_port) {
      http_port = https_port = 0;
    }
  }

  bool host_t::matches_ports(const json &media) const {
    return http_port && https_port && http_port != https_port && media.at("httpPort").is_number_integer() &&
           media.at("httpsPort").is_number_integer() && media.at("httpPort") == http_port && media.at("httpsPort") == https_port;
  }

  namespace {
    /** @brief Accept only the original session endpoint's explicit missing-window response. */
    bool window_absent(const reply_t &reply) {
      return reply.status == 404 && reply.body.is_object() && reply.body.value("error", "") == "pairing window not found";
    }

    /** @brief Compare live host evidence to the enrolled media identity and discovery endpoints. */
    bool same_media(const host_t &host, const json &media) {
      const auto digest = fingerprint(host.certificate);
      return !host.host.empty() && media.at("hostId") == host.host && !digest.empty() && media.at("mediaSha256") == digest &&
             host.matches_ports(media) && !media.at("generation").get<std::string>().empty();
    }

    /** @brief Require the exact role-exclusive business and media mapping. */
    bool installed(const context_t &ctx, const host_t &host, const json &media) {
      if (ctx.game == "LAB_DESKTOP") {
        return ctx.role == "desktop" && ctx.app == "7608024" && !host.desktop.empty() && ctx.version == host.desktop && media.at("desktop") == true;
      }
      return ctx.game == "LAB_GAME_01" && ctx.role == "game" && ctx.app == "1811640719" && !host.game.empty() && ctx.version == host.game && media.at("game") == true;
    }

    /** @brief Require a canonical nonempty media UUID, independent of the case of hex digits. */
    bool valid_uuid(std::string_view id) {
      if (id.size() != 36 || id == "00000000-0000-0000-0000-000000000000") {
        return false;
      }
      for (std::size_t i = 0; i < id.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
          if (id[i] != '-') {
            return false;
          }
        } else if (std::string_view("0123456789abcdefABCDEF").find(id[i]) == std::string_view::npos) {
          return false;
        }
      }
      return true;
    }

    /** @brief A managed pairing is named by the host from the lease, not from the untrusted devicename. */
    bool owned(const json &client, const json &state) {
      return !client.contains("directDesktopOrigin") && client.at("name") == state.at("session") && client.at("entryType") == state.at("role") &&
             valid_uuid(client.at("uuid").get<std::string>()) && (state.at("uuid") == "" || state.at("uuid") == client.at("uuid"));
    }

    /** @brief Require an independently enrolled host, usable ports and a distinct client leaf on D1. */
    bool registered_desktop(const host_t &host) {
      if (!host.registration || host.registration->profile != "LAB_1080P60" || !ulid(host.boot) || host.http_port == 47990 || host.https_port == 47990) {
        return false;
      }
      const auto &client = host.registration->client;
      return client.size() == 64 && client.find_first_not_of("0123456789abcdef") == std::string::npos && fingerprint(client) != fingerprint(host.certificate);
    }

    /** @brief Reject stale or cross-host context before posting or accepting a recovered window. */
    bool matches(const context_t &ctx, const host_t &host, const json &media) {
      if (ctx.terms || host.registration) {
        if (!ctx.terms || !registered_desktop(host) || !ulid(ctx.terms->attempt) || !ulid(ctx.lease) || ctx.terms->profile != host.registration->profile || ctx.game != "LAB_DESKTOP" || ctx.client != host.registration->client) {
          return false;
        }
      }
      return !ctx.lease.empty() && ctx.lease.size() <= 128 && ctx.lease.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-") == std::string::npos &&
             !ctx.asset.empty() && ctx.asset == host.asset && !ctx.boot.empty() && ctx.boot == host.boot && !ctx.host.empty() && ctx.host == host.host &&
             !ctx.tester.empty() && ctx.tester == host.tester && ctx.source == host.source && ctx.source != host.address && unicast(ctx.source) &&
             !ctx.source.starts_with("127.") && !fingerprint(ctx.client).empty() && ctx.limit > 0 && installed(ctx, host, media);
    }
  }  // namespace

  binding_t binding_t::for_authority() const {
    auto result = *this;
    if (!attempt.empty() && !uuid.empty()) {
      if (!valid_uuid(uuid)) {
        throw std::invalid_argument("invalid desktop client");
      }
      for (auto &ch : result.uuid) {
        if (ch >= 'A' && ch <= 'F') {
          ch += 'a' - 'A';
        }
      }
    }
    return result;
  }

  bool cleanup_t::complete() const {
    return window_closed == true && revoked == true && stream_stopped == true && inputs_idle == true && entry_closed == true && clean == true && save_required == false;
  }

  lease_t::lease_t(command_journal_t &journal, local_media_client_t &media, lab_t &authority, std::function<host_t()> probe, std::function<std::int64_t()> now):
      journal_(journal),
      media_(media),
      authority_(authority),
      probe_(std::move(probe)),
      now_(std::move(now)),
      state_(journal.checkpoint()),
      blocked_(!state_.is_null()) {}

  binding_t lease_t::binding() const {
    return {state_.at("command"), state_.at("session"), state_.at("lease"), state_.at("boot"), state_.at("role"), state_.at("uuid"), state_.at("deadline"), state_.value("attempt", "")};
  }

  bool lease_t::same_lifecycle() const {
    if (!authority_.capable()) {
      return false;
    }
    if (state_.is_null()) {
      return true;
    }
    // A legacy manual checkpoint cannot supply the missing D1 correlation by falling back to automatic cleanup.
    const bool manual = bool(authority_.manual_review);
    return state_.is_object() && state_.value("manualReview", json(false)) == manual &&
           (manual ? authority_.freeze && ulid(state_.value("attempt", "")) : !state_.contains("attempt"));
  }

  void lease_t::save(std::string_view phase) {
    state_["phase"] = phase;
    try {
      journal_.checkpoint(state_);
    } catch (...) {
      blocked_ = true;
      // A failed write must never promote an in-memory phase, especially "verified" or "cleaned".
      state_["phase"] = "frozen";
      state_["withdrawn"] = false;
      // A window may already exist. With storage unavailable, allow only a reduction of the
      // original durable grant. Never report cleanup, close an app or clear the checkpoint.
      try {
        const auto durable = journal_.checkpoint();
        const bool original = !durable.is_null() && durable.at("command") == state_.at("command") && durable.at("session") == state_.at("session");
        state_ = durable;
        if (original) {
          if (games_ && durable.contains("launch")) {
            try {
              games_->freeze(durable.at("launch").get<std::string>(), false);
            } catch (const std::exception &) {
              // Keep withdrawing the original media identity even when the launcher is unavailable.
            }
          }
          const auto observation = media_.observe();
          if (observation.at("hostId") == durable.at("host") && observation.at("mediaSha256") == durable.at("mediaDigest")) {
            const auto session = durable.at("session").get<std::string>();
            const auto window = media_.window(session);
            if (window.status == 200 && window.body.at("entryType") == durable.at("role")) {
              media_.close(session);
            }
            const auto clients = media_.clients();
            if (clients.size() == 1 && owned(clients.front(), durable) && (durable.at("uuid") != "" || durable.at("client") == fingerprint(clients.front().at("certificateSha256")))) {
              media_.unpair(clients.front().at("uuid"));
            }
          }
        }
      } catch (...) {
        // Keep the original persistence error and quarantine on any ambiguity.
      }
      throw;
    }
  }

  bool lease_t::idle(const host_t &host, const json &media) const {
    return host.captured && host.media_running && host.input_ready && host.telemetry && host.clean && unicast(host.address) && !host.address.starts_with("127.") &&
           !host.boot.empty() && same_media(host, media) &&
           media.at("persistent") == true && media.at("idle") == true && media.at("streams") == 0 && media.at("connected") == false &&
           media.at("appId") == "0" && media.at("pairingIdle") == true && media.at("inputsIdle") == true && media.at("inputReady") == true && media.at("inputInitialized") == true &&
           media.at("encrypted") == true && media.at("desktop") == true && media_.clients().empty();
  }

  bool lease_t::announce() {
    if (!authority_.capable()) {
      return false;
    }
    try {
      const auto host = probe_();
      const auto media = media_.observe();
      if (!authority_.evidence(host, media)) {
        blocked_ = true;
        return false;
      }
      if (!state_.is_null()) {
        if (blocked_ && state_.at("phase") != "cleaned" && state_.at("phase") != "frozen" && state_.at("phase") != "verified") {
          reconcile();
        }
        return false;
      }
      return !blocked_ && (!authority_.manual_review || (authority_.freeze && registered_desktop(host))) && idle(host, media);
    } catch (const std::exception &) {
      blocked_ = true;
      return false;
    }
  }

  void lease_t::disconnected() {
    authority_.negotiated = false;
    if (!state_.is_null()) {
      blocked_ = true;
      try {
        // An outstanding invitation is not an established stream. An active grant still has a hard expiry.
        if (state_.at("phase") == "waiting" || state_.at("phase") == "opening" || state_.at("phase") == "reporting" || state_.at("phase") == "authorizing" || state_.at("phase") == "arming") {
          revoke();
        }
      } catch (const std::exception &) {
        // Preserve the original durable marker for recovery on an isolated host.
      }
    }
  }

  std::string lease_t::execute(const json &message, bool replay) {
    const auto &type = message.at("type");
    const auto &payload = message.at("payload");
    if (type != "cmd.prepare" && type != "cmd.recycle") {
      return "unsupported_command";
    }
    if (!authority_.negotiated || (type == "cmd.prepare" && !authority_.capable())) {
      return "capability_unavailable";
    }
    try {
      if (type == "cmd.prepare") {
        if (replay) {
          // Only a durable report acknowledgement and fresh reconciliation can recover a lost result.
          return !state_.is_null() && state_.at("command") == payload.at("commandId") && reconcile() ? "" : "prepare_uncertain";
        }
        return prepare(payload, message.at("ts"));
      }
      if (state_.is_null() || state_.at("session") != payload.at("sessionId")) {
        return "wrong_session";
      }
      if (state_.contains("recycle") && state_.at("recycle") != payload.at("commandId")) {
        return "recycle_conflict";
      }
      if ((authority_.manual_review || state_.value("manualReview", false) || state_.contains("attempt")) && !same_lifecycle()) {
        return "recycle_unconfirmed";
      }
      if (state_.at("phase") == "cleaned") {
        return "";
      }
      if (state_.contains("attempt")) {
        const auto issued = message.at("ts").get<std::int64_t>();
        const auto now = now_();
        if (issued < 0 || now < issued || now - issued >= 600000 || !state_.value("revokedConfirmed", false)) {
          return "recycle_unconfirmed";
        }
      }
      state_["recycle"] = payload.at("commandId");
      state_["savePending"] = payload.contains("uploadUrl") || payload.contains("uploadId");
      save("frozen");
      return retry_cleanup() ? "" : "cleanup_unconfirmed";
    } catch (const std::exception &) {
      blocked_ = true;
      return "state_unknown";
    }
  }

  std::string lease_t::prepare(const json &payload, std::int64_t issued) {
    if (blocked_ || !state_.is_null()) {
      return "host_isolated";
    }
    if (payload.contains("downloadUrl") || (payload.contains("incrementalDownloadUrls") && !payload.at("incrementalDownloadUrls").empty())) {
      return "save_pending";
    }
    const auto command = payload.at("commandId").get<std::string>();
    const auto session = payload.at("sessionId").get<std::string>();
    const auto started = now_();
    if (!ulid(command) || !ulid(session) || issued < 0 || issued > started || started - issued >= 90000) {
      return "stale_command";
    }
    const bool manual = bool(authority_.manual_review);
    const auto host = probe_();
    const auto media = media_.observe();
    if (!idle(host, media) || !authority_.evidence(host, media)) {
      blocked_ = true;
      return "host_not_ready";
    }
    const auto ctx = authority_.context(command, session);
    if (ctx.terms && (!manual || !authority_.freeze || ctx.terms->prepare_deadline <= started || ctx.terms->prepare_deadline - issued > 90000)) {
      return "desktop_context_unavailable";
    }
    if (manual && (!ctx.terms || ctx.game != "LAB_DESKTOP")) {
      return "context_mismatch";
    }
    if (ctx.game == "LAB_GAME_01" && (!games_ || host.game.empty() || media.at("game") != true)) {
      return "game_launcher_unavailable";
    }
    if (ctx.command != command || ctx.session != session || payload.at("gameId") != ctx.game || !matches(ctx, host, media)) {
      return "context_mismatch";
    }
    const auto fresh = media_.observe();
    const auto current = probe_();
    if (!authority_.capable() || manual != bool(authority_.manual_review) || !idle(current, fresh) || fresh.at("generation") != media.at("generation") || current.certificate != host.certificate || current.address != host.address || !matches(ctx, current, fresh)) {
      blocked_ = true;
      return "host_changed";
    }
    auto commit = [&] {
      const auto now = now_();
      const auto limit = ctx.terms ? std::min(ctx.terms->window_limit, ctx.expires) : ctx.expires;
      if (!authority_.capable() || manual != bool(authority_.manual_review) || now < started || now - issued >= 90000 || limit <= now || limit - now < 1000 || (ctx.terms && (now >= ctx.terms->prepare_deadline || !authority_.freeze))) {
        return 0;
      }
      const auto seconds = static_cast<int>(std::min<std::int64_t>({120, ctx.limit, (limit - now) / 1000}));
      state_ = {{"session", session}, {"command", command}, {"lease", ctx.lease}, {"boot", ctx.boot}, {"host", ctx.host}, {"media", media.at("generation")}, {"role", ctx.role}, {"app", ctx.app}, {"client", fingerprint(ctx.client)}, {"uuid", ""}, {"deadline", now + seconds * 1000}, {"expires", ctx.expires}, {"tester", host.tester}, {"asset", host.asset}, {"mediaDigest", fingerprint(host.certificate)}, {"source", ctx.source}, {"address", host.address}, {"httpPort", host.http_port}, {"httpsPort", host.https_port}, {"version", ctx.version}, {"run", ""}, {"connected", false}, {"frame", false}};
      state_["manualReview"] = manual;
      if (ctx.terms) {
        state_["attempt"] = ctx.terms->attempt;
        state_["profile"] = ctx.terms->profile;
        state_["windowLimit"] = ctx.terms->window_limit;
        state_["prepareDeadline"] = ctx.terms->prepare_deadline;
      }
      save("opening");
      return seconds;
    };
    reply_t reply {};
    try {
      reply = media_.open(session, ctx.source, payload.at("pin"), ctx.role, commit);
    } catch (const std::exception &) {
      if (state_.is_null()) {
        return "window_not_started";
      }
      // The POST may have succeeded. Only read the original window and terminate an uncertain attempt.
    }
    if (reply.status != 201 || !reply.body.is_object() || !reply.body.contains("status") || reply.body.at("status") != "waiting") {
      blocked_ = true;
      save("frozen");
      const auto original = media_.window(session);
      if (original.status == 200 && original.body.at("entryType") == ctx.role) {
        revoke();
      }
      return reply.status == 503 && reply.body.is_object() && reply.body.value("error", "") == "game_launcher_unavailable" ? "game_launcher_unavailable" : "window_unconfirmed";
    }
    if (reply.observed_expiry) {
      if (*reply.observed_expiry > state_.at("deadline").get<std::int64_t>() || *reply.observed_expiry <= now_()) {
        revoke();
        return "window_unconfirmed";
      }
      state_["deadline"] = *reply.observed_expiry;
    }
    save("reporting");
    const auto valid = [&] {
      const auto now = now_();
      return same_lifecycle() && now >= started && now - issued < 90000 && now < state_.at("deadline").get<std::int64_t>() &&
             (!ctx.terms || now < ctx.terms->prepare_deadline);
    };
    bool acknowledged = false;
    try {
      acknowledged = valid() && authority_.report(binding().for_authority(), "window_open") && valid();
    } catch (const std::exception &) {
      // A lost report acknowledgement is not permission to publish a successful result.
    }
    if (!acknowledged) {
      revoke();
      return "window_report_unconfirmed";
    }
    save("waiting");
    return "";
  }

  void lease_t::freeze_desktop() {
    blocked_ = true;
    if (state_.contains("attempt") && !state_.value("admissionFrozen", false)) {
      try {
        state_["admissionFrozen"] = authority_.freeze && authority_.freeze(binding());
      } catch (const std::exception &) {
        state_["admissionFrozen"] = false;
      }
    }
  }

  bool lease_t::revoke() {
    freeze_desktop();
    if (state_.at("phase") != "frozen" || state_.value("withdrawn", false)) {
      state_["withdrawn"] = false;
      save("frozen");
    }
    freeze_game(false);
    const auto owner = binding();
    const auto current = media_.observe();
    if (current.at("hostId") != state_.at("host") || current.at("mediaSha256") != state_.at("mediaDigest") || (state_.contains("attempt") && current.at("generation") != state_.at("media"))) {
      return false;
    }
    if (!state_.value("closed", false)) {
      const auto before = media_.window(owner.session);
      if (before.status == 200 ? before.body.at("entryType") != owner.role : !window_absent(before)) {
        return false;
      }
      if (before.status == 200 && before.body.at("status") == "paired") {
        const auto uuid = before.body.at("clientUuid").get<std::string>();
        if (!valid_uuid(uuid) || (!owner.uuid.empty() && owner.uuid != uuid)) {
          return false;
        }
        state_["uuid"] = uuid;
        save("frozen");
      }
      // Recover a lost DELETE reply by querying the original session before touching the endpoint again.
      if (!state_.value("windowCloseIssued", false) || before.status == 200) {
        state_["windowCloseIssued"] = true;
        save("frozen");
        const auto closed = media_.close(owner.session);
        if (closed.status != 404 && (closed.status != 200 || closed.body.at("status") != "closed")) {
          return false;
        }
      }
      if (!window_absent(media_.window(owner.session))) {
        return false;
      }
      state_["closed"] = true;
      save("frozen");
    }
    // The handshake may have won the race between the first GET and DELETE.
    const auto list = media_.clients();
    if (!list.empty()) {
      if (list.size() != 1 || !owned(list.front(), state_)) {
        return false;
      }
      const auto uuid = list.front().at("uuid").get<std::string>();
      if (state_.at("uuid") == "" && fingerprint(list.front().at("certificateSha256")) != state_.at("client").get<std::string>()) {
        return false;
      }
      state_["uuid"] = uuid;
      state_["unpairIssued"] = true;
      state_["unpairRejected"] = false;
      save("frozen");
      if (!media_.unpair(uuid)) {
        state_["unpairRejected"] = true;
        save("frozen");
        return false;
      }
      state_["unpaired"] = true;
      save("frozen");
    }
    if (!media_.clients().empty()) {
      return false;
    }
    const auto after = media_.observe();
    if (after.at("hostId") != state_.at("host") || after.at("mediaSha256") != state_.at("mediaDigest") || after.at("persistent") != true || after.at("pairingIdle") != true || state_.value("unpairRejected", false) || (state_.contains("attempt") && (!state_.value("admissionFrozen", false) || after.at("generation") != state_.at("media")))) {
      return false;
    }
    // A missing UUID alone cannot prove a lost POST committed. Require a durable clean snapshot plus an independent refusal.
    if (state_.at("uuid") != "" && !state_.value("unpaired", false) && !(state_.value("unpairIssued", false) && authority_.negotiated && authority_.denied(binding()))) {
      return false;
    }
    // This marker only suppresses redundant local retries. Cleanup and recheck still require fresh evidence.
    state_["withdrawn"] = true;
    save("frozen");
    return true;
  }

  bool lease_t::reconcile() {
    blocked_ = true;
    if (state_.is_null() || !authority_.capable()) {
      return false;
    }
    try {
      const auto &phase = state_.at("phase");
      if (phase == "cleaned" || phase == "verified" || phase == "frozen") {
        return false;
      }
      const auto owner = binding();
      const auto host = probe_();
      const auto media = media_.observe();
      const bool stale_boot = (phase == "waiting" || phase == "authorized") && host.boot != owner.boot;
      if (stale_boot || !same_lifecycle() || phase == "opening" || phase == "reporting" || phase == "authorizing" || phase == "arming") {
        if (media.at("generation") == state_.at("media") && media.at("hostId") == state_.at("host")) {
          revoke();
        }
        return false;
      }
      const auto ctx = authority_.context(owner.command, owner.session);
      if (state_.contains("attempt") != ctx.terms.has_value() || (ctx.terms && (ctx.terms->attempt != owner.attempt || state_.at("profile") != ctx.terms->profile || state_.at("prepareDeadline") != ctx.terms->prepare_deadline || state_.at("windowLimit") != ctx.terms->window_limit))) {
        return false;
      }
      if ((state_.at("phase") != "waiting" && state_.at("phase") != "authorized") || host.boot != owner.boot || ctx.lease != owner.lease || ctx.command != owner.command || ctx.session != owner.session || ctx.role != owner.role || ctx.expires != state_.at("expires") || state_.at("asset") != host.asset || state_.at("version") != ctx.version || state_.at("tester") != host.tester || state_.at("mediaDigest") != fingerprint(host.certificate) || !same_media(host, media) || !host.media_running || !host.input_ready || state_.at("source") != ctx.source || state_.at("address") != host.address || fingerprint(ctx.client) != state_.at("client").get<std::string>() || !matches(ctx, host, media) || media.at("generation") != state_.at("media")) {
        return false;
      }
      blocked_ = false;
      return poll();
    } catch (const std::exception &) {
      blocked_ = true;
      return false;
    }
  }

  std::int64_t lease_t::record_desktop_event(const std::string &kind, const std::string &source) {
    const auto stamp = now_();
    state_["lastMediaEvents"][kind] = {{"sessionId", state_.at("session")}, {"runId", state_.at("run")}, {"ts", stamp}, {"reason", source}};
    return stamp;
  }

  void lease_t::event(const std::string &kind, const std::string &source) {
    auto message = envelope("event", {{"kind", kind}, {"sessionId", state_.at("session")}, {"reason", source}});
    if (state_.contains("attempt")) {
      message["ts"] = record_desktop_event(kind, source);
    }
    if (state_.at("phase") == "authorized") {
      save("authorized");
    }
    authority_.event(message);
  }

  bool lease_t::poll() {
    if (state_.is_null()) {
      return false;
    }
    if (!same_lifecycle() && !blocked_) {
      disconnected();
      return false;
    }
    if (blocked_) {
      try {
        const auto &phase = state_.at("phase");
        const bool invite = phase == "waiting" || phase == "opening" || phase == "reporting" || phase == "authorizing" || phase == "arming";
        const bool isolated_expired = phase == "isolated" && now_() >= state_.at(state_.at("uuid") == "" ? "deadline" : "expires").get<std::int64_t>();
        if (isolated_expired || (invite && (!same_lifecycle() || now_() >= state_.at("deadline").get<std::int64_t>())) || (phase == "authorized" && now_() >= state_.at("expires").get<std::int64_t>()) || (phase == "frozen" && !state_.value("withdrawn", false))) {
          revoke();
        }
      } catch (const std::exception &) {
        // A failed offline revocation cannot be reported as a successful recycle.
      }
      return false;
    }
    try {
      const auto owner = binding();
      const auto media = media_.observe();
      if (state_.contains("attempt")) {
        const auto host = probe_();
        if (!registered_desktop(host) || host.boot != owner.boot || host.host != state_.at("host").get<std::string>() || state_.at("asset") != host.asset || state_.at("version") != host.desktop || state_.at("source") != host.source || state_.at("address") != host.address || state_.at("tester") != host.tester || !same_media(host, media) || state_.at("profile") != host.registration->profile || state_.at("client") != fingerprint(host.registration->client) || !host.media_running || !host.input_ready || media.at("inputReady") != true || media.at("inputInitialized") != true) {
          revoke();
          return false;
        }
      }
      if (media.at("generation") != state_.at("media") || media.at("hostId") != state_.at("host") || media.at("persistent") != true || media.at("mediaSha256") != state_.at("mediaDigest") || media.at("httpPort") != state_.at("httpPort") || media.at("httpsPort") != state_.at("httpsPort") || media.at("encrypted") != true || now_() >= state_.at("expires").get<std::int64_t>()) {
        revoke();
        return false;
      }
      auto window = media_.window(owner.session);
      if (window.status != 200 || window.body.at("entryType") != owner.role || (owner.uuid.empty() && now_() >= owner.deadline)) {
        revoke();
        return false;
      }
      const auto clients = media_.clients();
      if (owner.uuid.empty() && (window.body.at("status") == "waiting" || window.body.at("status") == "pairing")) {
        if (clients.empty()) {
          return true;
        }
        // The handshake can complete between the window and list reads. Confirm it without another POST.
        window = media_.window(owner.session);
      }
      if (window.status != 200 || window.body.at("entryType") != owner.role || window.body.at("status") != "paired" || clients.size() != 1 || !owned(clients.front(), state_) || window.body.at("clientUuid") != clients.front().at("uuid") || clients.front().at("enabled") != true || fingerprint(clients.front().at("certificateSha256")) != state_.at("client").get<std::string>()) {
        revoke();
        return false;
      }
      if (owner.uuid.empty()) {
        state_["uuid"] = window.body.at("clientUuid");
        save("authorizing");
        bool acknowledged = false;
        try {
          // Reading trust and committing the UUID can consume the rest of a short invitation.
          acknowledged = same_lifecycle() && now_() < owner.deadline && authority_.report(binding().for_authority(), "authorized");
        } catch (const std::exception &) {
          // The client must not retain permission when report delivery is ambiguous.
        }
        if (!acknowledged || !same_lifecycle() || now_() >= owner.deadline) {
          revoke();
          return false;
        }
        if (owner.role == "game" && !arm_game()) {
          revoke();
          return false;
        }
        save("authorized");
      }
      if (owner.role == "game") {
        // Observing a pending broker can start the title. Only the selected media entry may consume that permit.
        const bool selected = media.at("appId") != "0";
        if ((selected && (media.at("appId") != state_.at("app") || media.at("appOwner") != owner.session)) || ((selected || state_.contains("gamePid")) && !poll_game()) || (media.at("connected") == true && !state_.contains("gamePid"))) {
          revoke();
          return false;
        }
      }
      if (media.at("connected") == true) {
        const auto run = media.at("runId").get<std::string>();
        if (media.at("streams") != 1 || run.empty() || media.at("appOwner") != owner.session || media.at("appId") != state_.at("app") || fingerprint(media.at("certificateSha256")) != state_.at("client").get<std::string>()) {
          revoke();
          return false;
        }
        if (state_.at("run") != run) {
          if (state_.at("connected") == true) {
            state_["connected"] = false;
            event("CLIENT_DISCONNECTED", "rtsp_slot_replaced");
          }
          state_["run"] = run;
          state_["connected"] = true;
          state_["frame"] = false;
          event("CLIENT_CONNECTED", "enet_control");
        }
        if (state_.at("connected") == true && state_.at("frame") == false && media.at("frameSent") == true) {
          state_["frame"] = true;
          event("FIRST_FRAME", "complete_video_send");
        }
      } else if (state_.at("connected") == true) {
        state_["connected"] = false;
        event("CLIENT_DISCONNECTED", "enet_control");
      }
      return true;
    } catch (const std::exception &) {
      blocked_ = true;
      try {
        if (state_.at("phase") != "frozen") {
          revoke();
        }
      } catch (const std::exception &) {
        // Failure to inspect trust blocks reuse. Do not issue another unpair from this path.
      }
      return false;
    }
  }
}  // namespace denbar::instance

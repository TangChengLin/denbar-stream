/**
 * @file src/denbar/instance/recycle.cpp
 * @brief Freeze, revoke and verify cleanup of the original lease before an explicit recheck.
 */
// local includes
#include "lease.h"

namespace denbar::instance {
  namespace {
    /** @brief A new process, tenant or network enrollment cannot inherit cleanup authority. */
    bool original_host(const host_t &host, const json &media, const json &state) {
      return state.at("asset") == host.asset && state.at("host") == host.host && state.at("boot") == host.boot &&
             state.at("tester") == host.tester && state.at("address") == host.address && state.at("source") == host.source &&
             state.at("mediaDigest") == fingerprint(host.certificate) && media.at("mediaSha256") == state.at("mediaDigest") &&
             media.at("generation") == state.at("media") && media.at("hostId") == host.host &&
             host.matches_ports(media) && media.at("httpPort") == state.at("httpPort") && media.at("httpsPort") == state.at("httpsPort");
    }
  }  // namespace

  bool lease_t::apply(const desktop_update_t &update) {
    if (!state_.is_object() || !state_.contains("attempt") || !same_lifecycle()) {
      return false;
    }
    const auto &expected = update.owner;
    try {
      const auto owner = binding().for_authority();
      const auto isolate = [&] {
        // Only fence the durable owner. A conflicting update never names the client to unpair.
        freeze_desktop();
        if (state_.at("phase") != "cleaned" && !state_.value("revokedConfirmed", false)) {
          save("isolated");
        }
      };
      // Host observation may block or fail. First prevent new input and persist the withdrawal intent
      // so restart reconciliation cannot promote the previous authorized checkpoint.
      const bool withdrawing = update.action == desktop_action_e::revoke;
      if (withdrawing) {
        isolate();
      }
      if (owner.command != expected.command || owner.session != expected.session || owner.lease != expected.lease || owner.boot != expected.boot || owner.role != expected.role || owner.attempt != expected.attempt || (!expected.uuid.empty() && expected.uuid != owner.uuid) || probe_().boot != owner.boot) {
        if (!withdrawing) {
          isolate();
        }
        return false;
      }
      if (update.action == desktop_action_e::hold) {
        if (blocked_ || !expected.uuid.empty() || state_.at("expires") != update.expires || (state_.at("phase") != "waiting" && state_.at("phase") != "authorized")) {
          isolate();
          return false;
        }
        return poll();
      }
      if (update.action == desktop_action_e::closed) {
        if (state_.at("phase") != "cleaned" || !state_.value("revokedConfirmed", false) || expected.uuid != owner.uuid) {
          return false;
        }
        if (!state_.value("terminal", false)) {
          state_["terminal"] = true;
          save("cleaned");
        }
        return true;
      }
      if (!withdrawing) {
        return false;
      }
      if (state_.value("revokedConfirmed", false)) {
        return expected.uuid == owner.uuid;
      }
      // A null UUID can race a native handshake. Always inspect the original window and durable list.
      bool verified = false;
      try {
        if (revoke()) {
          const auto after = media_.observe();
          verified = original_host(probe_(), after, state_) && after.at("persistent") == true && after.at("pairingIdle") == true &&
                     after.at("idle") == true && after.at("connected") == false && after.at("streams") == 0 &&
                     after.at("inputsIdle") == true && media_.clients().empty() && authority_.denied(binding());
        }
      } catch (const std::exception &) {
        // Preserve the original owner and report uncertainty, including a lost local response.
      }
      if (!verified) {
        authority_.report(binding().for_authority(), "failed");
        return false;
      }
      if (state_.at("connected") == true) {
        // A forced stop is local cleanup evidence. The D1 transcript has no extra outbound event here.
        state_["connected"] = false;
        record_desktop_event("CLIENT_DISCONNECTED", "withdrawal_verified");
        save("frozen");
      }
      if (!same_lifecycle() || !authority_.report(binding().for_authority(), "revoked") || !same_lifecycle()) {
        return false;
      }
      state_["revokedConfirmed"] = true;
      save("frozen");
      return true;
    } catch (const std::exception &) {
      blocked_ = true;
      return false;
    }
  }

  bool lease_t::retry_cleanup() {
    blocked_ = true;
    if (state_.is_null() || !state_.contains("recycle") || !authority_.negotiated || ((state_.value("manualReview", false) || authority_.manual_review || state_.contains("attempt")) && (!same_lifecycle() || !state_.value("revokedConfirmed", false)))) {
      return false;
    }
    if (state_.at("phase") == "cleaned") {
      return true;
    }
    cleanup_t proof;
    const auto inspect = [&] {
      if (!revoke()) {
        proof.window_closed = state_.value("closed", false);
        proof.revoked = false;
        return;
      }
      proof.window_closed = true;
      const auto owner = binding();
      proof.revoked = owner.uuid.empty() || authority_.denied(owner);
      const auto snapshot = media_.observe();
      proof.stream_stopped = snapshot.at("idle") == true && snapshot.at("connected") == false && snapshot.at("streams") == 0;
      proof.inputs_idle = snapshot.at("inputsIdle").get<bool>();
      proof.save_required = state_.at("savePending") == true ? std::optional<bool>(true) : authority_.save_required(owner);
      const auto host = probe_();
      const bool same = original_host(host, snapshot, state_);
      if (same && proof.revoked == true && proof.save_required == false && proof.stream_stopped == true && proof.inputs_idle == true && host.clean && freeze_game(true)) {
        proof.entry_closed = snapshot.at("appId") == "0";
        if (snapshot.at("appId") == state_.at("app") && snapshot.at("appOwner") == owner.session && !state_.contains("closeIssued")) {
          // A lost close response is resolved from a fresh snapshot. Never issue a second global close.
          state_["closeIssued"] = true;
          save("frozen");
          proof.entry_closed = media_.close_app();
        }
        const auto after = media_.observe();
        proof.entry_closed = proof.entry_closed == true && after.at("appId") == "0";
        // Capture and input availability are independently rechecked only on the authority's next request.
        const auto verified = probe_();
        proof.clean = original_host(verified, after, state_) && verified.clean && after.at("persistent") == true &&
                      after.at("pairingIdle") == true && after.at("inputsIdle") == true && after.at("streams") == 0 &&
                      after.at("idle") == true && after.at("connected") == false && media_.clients().empty();
      }
    };
    try {
      inspect();
      if (proof.complete()) {
        save("verified");
      }
    } catch (const std::exception &) {
      // Missing fields stay unknown, including a post-close snapshot lost during a media restart.
      proof.clean.reset();
    }
    try {
      const auto &confirm = authority_.manual_review ? authority_.manual_review : authority_.cleanup;
      if (same_lifecycle() && confirm(binding(), proof) && same_lifecycle() && proof.complete() && state_.at("phase") == "verified") {
        save("cleaned");
        return true;
      }
    } catch (const std::exception &) {
      // No cleanup acknowledgement means no recheck even if the local media looks idle.
    }
    return false;
  }

  bool lease_t::recheck(const std::string &session, const std::string &lease, const std::string &boot, const std::string &tester) {
    if (!same_lifecycle() || authority_.manual_review || state_.is_null() || state_.at("phase") != "cleaned" || state_.at("session") != session || state_.at("lease") != lease || state_.at("boot") != boot || state_.at("tester") != tester) {
      return false;
    }
    try {
      const auto host = probe_();
      const auto media = media_.observe();
      if (!original_host(host, media, state_) || !idle(host, media) || !authority_.evidence(host, media)) {
        return false;
      }
      journal_.checkpoint(nullptr);
      state_ = nullptr;
      blocked_ = false;
      return true;
    } catch (const std::exception &) {
      return false;
    }
  }
}  // namespace denbar::instance

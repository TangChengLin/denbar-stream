/**
 * @file src/denbar/session_policy.cpp
 * @brief Generation-based streaming and configuration admission.
 */

// standard includes
#include <limits>

// local includes
#include "session_policy.h"

namespace denbar {
  std::expected<lease_token_t, std::string> admission_gate::reserve(std::string client_id) {
    std::lock_guard lock(mutex_);
    if (client_id.empty()) {
      return std::unexpected("invalid client identity");
    }
    if (state_ != admission_state_e::idle) {
      return std::unexpected("host busy");
    }
    if (generation_ == std::numeric_limits<lease_token_t>::max()) {
      return std::unexpected("admission generation exhausted; restart required");
    }
    state_ = admission_state_e::reserved;
    return ++generation_;
  }

  bool admission_gate::activate(lease_token_t token) {
    std::lock_guard lock(mutex_);
    if (!token || token != generation_ || state_ != admission_state_e::reserved) {
      return false;
    }
    state_ = admission_state_e::active;
    return true;
  }

  void admission_gate::release(lease_token_t token) {
    std::lock_guard lock(mutex_);
    if (token && token == generation_ && (state_ == admission_state_e::reserved || state_ == admission_state_e::active)) {
      state_ = admission_state_e::idle;
    }
  }

  bool admission_gate::expire_reserved(lease_token_t token) {
    std::lock_guard lock(mutex_);
    if (!token || token != generation_ || state_ != admission_state_e::reserved) {
      return false;
    }
    state_ = admission_state_e::idle;
    return true;
  }

  bool admission_gate::is_reserved(lease_token_t token) const {
    std::lock_guard lock(mutex_);
    return token && token == generation_ && state_ == admission_state_e::reserved;
  }

  std::expected<lease_token_t, std::string> admission_gate::begin_config_update() {
    std::lock_guard lock(mutex_);
    if (state_ != admission_state_e::idle) {
      return std::unexpected("host busy");
    }
    if (generation_ == std::numeric_limits<lease_token_t>::max()) {
      return std::unexpected("admission generation exhausted; restart required");
    }
    state_ = admission_state_e::configuring;
    return ++generation_;
  }

  void admission_gate::end_config_update(lease_token_t token) {
    std::lock_guard lock(mutex_);
    if (token && token == generation_ && state_ == admission_state_e::configuring) {
      state_ = admission_state_e::idle;
    }
  }

  std::expected<lease_token_t, std::string> admission_gate::begin_cancel() {
    std::lock_guard lock(mutex_);
    if (state_ == admission_state_e::configuring) {
      return std::unexpected("host configuration busy");
    }
    if (generation_ == std::numeric_limits<lease_token_t>::max()) {
      return std::unexpected("admission generation exhausted; restart required");
    }
    state_ = admission_state_e::configuring;
    return ++generation_;
  }

  admission_state_e admission_gate::state() const {
    std::lock_guard lock(mutex_);
    return state_;
  }

  admission_lease::admission_lease(admission_gate &gate, lease_token_t token):
      gate_(gate),
      token_(token) {}

  admission_lease::~admission_lease() {
    release();
  }

  lease_token_t admission_lease::token() const {
    return token_;
  }

  bool admission_lease::activate() {
    return gate_.activate(token_);
  }

  bool admission_lease::expire_reserved() {
    return gate_.expire_reserved(token_);
  }

  bool admission_lease::is_reserved() const {
    return gate_.is_reserved(token_);
  }

  void admission_lease::release() {
    gate_.release(token_);
  }

  admission_gate &session_gate() {
    // Global RTSP timer callbacks may release their final lease during static
    // destruction. Keep the authority alive through process termination.
    static auto *gate = new admission_gate;
    return *gate;
  }

  std::mutex &session_lifecycle_mutex() {
    static auto *mutex = new std::mutex;
    return *mutex;
  }
}  // namespace denbar

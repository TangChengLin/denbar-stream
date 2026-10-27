/**
 * @file src/denbar/host.cpp
 * @brief Bind durable profile transitions to actual host startup and diagnostics.
 */

// standard includes
#include <algorithm>
#include <atomic>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "../crypto.h"
#include "../utility.h"
#include "host.h"

namespace denbar {
  namespace {
    std::atomic<std::shared_ptr<host_runtime>> current_host;  ///< Lifetime-safe startup/HTTP runtime registry.

    /**
     * @brief Generate a public correlation/revision ID from cryptographic random bytes.
     *
     * @return Hexadecimal identifier.
     */
    std::string new_id() {
      return util::hex_vec(crypto::rand(16));
    }
  }  // namespace

  host_runtime::host_runtime(std::filesystem::path path, admission_gate &gate, std::function<void()> restart, profile_writer_t writer):
      store_(std::move(path), gate, std::move(writer)),
      gate_(gate),
      restart_(std::move(restart)) {}

  host_runtime::~host_runtime() {
    if (restart_token_) {
      gate_.end_config_update(*restart_token_);
    }
  }

  std::expected<void, std::string> host_runtime::prepare_restart() {
    std::lock_guard lock(mutex_);
    if (!initialized_ || !restart_ || restart_token_ || restart_requested_) {
      return std::unexpected("restart is unavailable or already pending");
    }
    const auto token = gate_.begin_config_update();
    if (!token) {
      return std::unexpected(token.error());
    }
    restart_token_ = *token;
    return {};
  }

  profile_status_t host_runtime::initialize() {
    std::lock_guard lock(mutex_);
    if (initialized_) {
      return store_.status();
    }
    initialized_ = true;
    const auto status = store_.recover();
    diagnostics_.profile_revision = status.active ? status.active->revision : "";
    diagnostics_.selection.requested_encoder = status.active ? status.active->encoder : "";
    diagnostics_.stage = "startup";
    diagnostics_.error = status.error;
    return status;
  }

  std::shared_ptr<const profile_t> host_runtime::active_profile() const {
    return store_.status().active;
  }

  profile_status_t host_runtime::profile_status() const {
    return store_.status();
  }

  void host_runtime::ready(ready_component_e component) {
    bool restart = false;
    {
      std::lock_guard lock(mutex_);
      if (!initialized_ || startup_done_) {
        return;
      }
      const auto index = static_cast<unsigned>(component);
      if (index > static_cast<unsigned>(ready_component_e::management)) {
        return;
      }
      readiness_ |= 1u << index;
      constexpr unsigned all_components = (1u << (static_cast<unsigned>(ready_component_e::management) + 1u)) - 1u;
      if (readiness_ != all_components) {
        return;
      }
      startup_done_ = true;
      if (const auto result = store_.confirm_startup(); !result) {
        diagnostics_.stage = "startup_failed";
        diagnostics_.error = result.error();
        if (store_.status().restart_pending) {
          const auto rollback = store_.rollback(result.error());
          restart = rollback.has_value();
          if (!rollback) {
            diagnostics_.error = rollback.error();
          }
        }
      } else {
        diagnostics_.stage = "ready";
        diagnostics_.error = store_.status().error;
      }
    }
    if (restart) {
      request_restart();
    }
  }

  void host_runtime::startup_failed(std::string reason) {
    bool restart = false;
    {
      std::lock_guard lock(mutex_);
      if (startup_done_) {
        return;
      }
      startup_done_ = true;
      diagnostics_.stage = "startup_failed";
      diagnostics_.error = reason;
      if (store_.status().restart_pending) {
        const auto result = store_.rollback(std::move(reason));
        restart = result.has_value();
        if (!result) {
          diagnostics_.error = result.error();
        }
      } else {
        store_.block_startup(std::move(reason));
      }
    }
    if (restart) {
      request_restart();
    }
  }

  std::expected<std::string, std::string> host_runtime::apply(std::string_view text, std::string_view expected_revision) {
    std::lock_guard lock(mutex_);
    if (!restart_) {
      return std::unexpected("platform restart is unavailable");
    }
    auto result = store_.stage(text, expected_revision, new_id());
    if (result) {
      diagnostics_.stage = "restart_pending";
      diagnostics_.error.clear();
    }
    return result;
  }

  void host_runtime::request_restart() {
    std::function<void()> restart;
    {
      std::lock_guard lock(mutex_);
      if (restart_requested_) {
        return;
      }
      restart_requested_ = true;
      restart = restart_;
    }
    try {
      if (restart) {
        restart();
      }
    } catch (...) {
      record_error("restart_failed", "platform restart request failed; previous profile remains in the transaction journal");
    }
  }

  void host_runtime::record_selection(selection_result_t selection, std::string_view run_id) {
    std::lock_guard lock(mutex_);
    if (!run_id.empty() && run_id != diagnostics_.run_id) {
      return;
    }
    diagnostics_.selection = std::move(selection);
  }

  std::string host_runtime::begin_run() {
    std::lock_guard lock(mutex_);
    diagnostics_.run_id = new_id();
    run_started_ = std::chrono::steady_clock::now();
    diagnostics_.stage_timing.emplace();
    const auto profile = store_.status().active;
    diagnostics_.profile_revision = profile ? profile->revision : "";
    diagnostics_.requested_media.reset();
    diagnostics_.encoder_configuration.reset();
    diagnostics_.codec_implementation.clear();
    diagnostics_.stage = "reserved";
    diagnostics_.error.clear();
    return diagnostics_.run_id;
  }

  void host_runtime::record_request(mode_request_t request, std::string_view run_id) {
    std::lock_guard lock(mutex_);
    if (!run_id.empty() && run_id != diagnostics_.run_id) {
      return;
    }
    diagnostics_.requested_media = std::move(request);
    if (diagnostics_.stage_timing && !diagnostics_.stage_timing->negotiated_us) {
      diagnostics_.stage_timing->negotiated_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - run_started_).count();
    }
    diagnostics_.stage = "negotiated";
  }

  void host_runtime::record_encoder(mode_request_t media, std::string codec, std::string_view run_id) {
    std::lock_guard lock(mutex_);
    if (!run_id.empty() && run_id != diagnostics_.run_id) {
      return;
    }
    diagnostics_.encoder_configuration = std::move(media);
    diagnostics_.codec_implementation = std::move(codec);
    if (diagnostics_.stage_timing && !diagnostics_.stage_timing->encoder_created_us) {
      diagnostics_.stage_timing->encoder_created_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - run_started_).count();
    }
    diagnostics_.stage = "encoder_created";
  }

  void host_runtime::record_error(std::string stage, std::string reason, std::string_view run_id) {
    std::lock_guard lock(mutex_);
    if (!run_id.empty() && run_id != diagnostics_.run_id) {
      return;
    }
    diagnostics_.stage = std::move(stage);
    diagnostics_.error = std::move(reason);
    if (diagnostics_.stage_timing && !diagnostics_.stage_timing->error_us) {
      diagnostics_.stage_timing->error_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - run_started_).count();
    }
  }

  std::string host_runtime::management_json() const {
    std::lock_guard lock(mutex_);
    const auto status = store_.status();
    auto json = nlohmann::json::parse(serialize_diagnostics(diagnostics_));
    json["activeProfile"] = status.active ? nlohmann::json::parse(serialize_profile(*status.active)) : nlohmann::json(nullptr);
    json["busy"] = gate_.state() != admission_state_e::idle;
    json["restartPending"] = status.restart_pending;
    json["pendingRevision"] = status.pending_revision;
    json["blocked"] = status.blocked;
    json["canApply"] = status.can_apply;
    json["error"] = diagnostics_.error.empty() ? status.error : diagnostics_.error;
    return json.dump(2);
  }

  std::string host_runtime::diagnostics_json() const {
    std::lock_guard lock(mutex_);
    return serialize_diagnostics(diagnostics_);
  }

  void overlay_profile(config::video_t &video, const profile_t &profile) {
    video.capture = profile.capture;
    video.encoder = profile.encoder;
    video.adapter_name = profile.adapter_name;
    video.output_name = profile.output_id;
    video.hevc_mode = std::ranges::any_of(profile.allowed_modes, [&](const auto &mode) {
      return mode_enabled(profile, mode) && mode.codec == "hevc";
    }) ?
                        2 :
                        1;
    video.av1_mode = 1;
  }

  bool profile_manages_key(std::string_view name) {
    return name == "capture" || name == "encoder" || name == "adapter_name" || name == "output_name" || name == "hevc_mode" || name == "av1_mode";
  }

  void set_host_runtime(std::shared_ptr<host_runtime> runtime) {
    current_host.store(std::move(runtime));
  }

  std::shared_ptr<host_runtime> get_host_runtime() {
    return current_host.load();
  }

  std::shared_ptr<const profile_t> active_profile() {
    const auto host = get_host_runtime();
    return host ? host->active_profile() : nullptr;
  }
}  // namespace denbar

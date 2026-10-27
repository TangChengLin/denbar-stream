/**
 * @file src/denbar/host.h
 * @brief Startup readiness, profile authority and management integration for one host process.
 */
#pragma once

// standard includes
#include <chrono>

// local includes
#include "../config.h"
#include "diagnostics.h"
#include "profile_store.h"

namespace denbar {
  /**
   * @brief Independently verified startup prerequisites.
   */
  enum class ready_component_e {
    video,  ///< Actual encoder validation completed.
    http,  ///< GameStream HTTP listener is serving.
    https,  ///< GameStream HTTPS listener is serving.
    rtsp,  ///< RTSP listener and its handler loop are running.
    management  ///< Authenticated management HTTPS listener is serving.
  };

  /**
   * @brief Own one startup generation and its immutable running profile.
   */
  class host_runtime {
  public:
    /**
     * @brief Bind configuration admission and the existing platform restart mechanism.
     * @param path Profile file beside the selected Sunshine configuration.
     * @param gate Shared admission authority.
     * @param restart Existing platform restart callback, invoked only when explicitly requested.
     * @param writer Filesystem boundary used for deterministic startup-failure testing.
     */
    host_runtime(std::filesystem::path path, admission_gate &gate, std::function<void()> restart, profile_writer_t writer = write_profile_file);
    /** @brief Release a retained ordinary-restart reservation at process teardown. */
    ~host_runtime();
    /**
     * @brief Recover one startup generation before probing or binding listeners.
     *
     * @return Startup state.
     */
    profile_status_t initialize();
    /**
     * @brief Read the immutable running profile, including when startup is blocked.
     *
     * @return Active policy or upstream mode.
     */
    std::shared_ptr<const profile_t> active_profile() const;
    /**
     * @brief Read a coherent store snapshot.
     *
     * @return Pending/error/active configuration state.
     */
    profile_status_t profile_status() const;
    /**
     * @brief Report an actually ready startup component, never just thread creation.
     *
     * @param component Ready component.
     */
    void ready(ready_component_e component);
    /**
     * @brief Block failed startup and roll back a new candidate before requesting a clean restart.
     *
     * @param reason Safe diagnostic.
     */
    void startup_failed(std::string reason);
    /**
     * @brief Stage an authenticated profile update without mutating live config.
     *
     * @param text Profile JSON.
     * @param expected_revision Observed active revision.
     * @return Fresh server revision or error.
     */
    std::expected<std::string, std::string> apply(std::string_view text, std::string_view expected_revision);
    /**
     * @brief Request the platform restart after the management response is queued.
     */
    void request_restart();
    /**
     * @brief Reserve idle ownership until an authenticated ordinary restart exits the process.
     * @return Success or busy/unavailable without interrupting a stream.
     */
    std::expected<void, std::string> prepare_restart();
    /**
     * @brief Record actual devices independently of requested profile fields.
     *
     * @param selection Observed identity and result.
     * @param run_id Owning session generation, or empty for process startup observations.
     */
    void record_selection(selection_result_t selection, std::string_view run_id = {});
    /**
     * @brief Begin a correlated run before launch side effects.
     *
     * @return New public run ID.
     */
    std::string begin_run();
    /**
     * @brief Record original client media parameters.
     *
     * @param request Complete RTSP request.
     * @param run_id Owning session generation; stale observations are ignored.
     */
    void record_request(mode_request_t request, std::string_view run_id = {});
    /**
     * @brief Record a successfully created encoder's configuration.
     *
     * @param media Encoder settings.
     * @param codec Concrete codec implementation.
     * @param run_id Owning session generation; stale observations are ignored.
     */
    void record_encoder(mode_request_t media, std::string codec, std::string_view run_id = {});
    /**
     * @brief Preserve an explicit pipeline error.
     *
     * @param stage Failed stage.
     * @param reason Credential-free diagnostic.
     * @param run_id Owning session generation, or empty for process-level errors.
     */
    void record_error(std::string stage, std::string reason, std::string_view run_id = {});
    /**
     * @brief Serialize management state without credentials.
     *
     * @return JSON snapshot.
     */
    std::string management_json() const;
    /**
     * @brief Serialize the last correlated pipeline observations.
     *
     * @return JSON diagnostic snapshot.
     */
    std::string diagnostics_json() const;

  private:
    profile_store store_;  ///< Transaction owner, including its process-wide file lock.
    admission_gate &gate_;  ///< Same authority used by launch, RTSP and configuration.
    std::function<void()> restart_;  ///< Existing platform mechanism, not a new service manager.
    mutable std::mutex mutex_;  ///< Protects diagnostics and readiness aggregation.
    diagnostic_snapshot_t diagnostics_;  ///< Typed observations only.
    std::chrono::steady_clock::time_point run_started_;  ///< Clock origin valid only when stage_timing exists.
    unsigned readiness_ {};  ///< Each required component contributes one bit.
    bool initialized_ {};  ///< Startup recovery has completed once.
    bool startup_done_ {};  ///< Terminal startup state prevents stale readiness confirmations.
    bool restart_requested_ {};  ///< Idempotence for restart scheduling.
    std::optional<lease_token_t> restart_token_;  ///< Ordinary restart excludes new sessions until process teardown.
  };

  /**
   * @brief Overlay only supported Sunshine video settings after ordinary config and CLI parsing.
   *
   * @param video Startup video config.
   * @param profile Authority.
   */
  void overlay_profile(config::video_t &video, const profile_t &profile);
  /**
   * @brief Identify Sunshine settings controlled by a Denbar profile.
   *
   * @param name Configuration key.
   * @return Whether the profile owns the key.
   */
  bool profile_manages_key(std::string_view name);
  /**
   * @brief Install the process runtime before listeners start; tests restore their previous runtime.
   *
   * @param runtime New owner or null.
   */
  void set_host_runtime(std::shared_ptr<host_runtime> runtime);
  /**
   * @brief Obtain a lifetime-safe process runtime snapshot.
   *
   * @return Current host runtime or null for upstream-only tests.
   */
  std::shared_ptr<host_runtime> get_host_runtime();
  /**
   * @brief Read the process's immutable active profile.
   *
   * @return Policy or null when none is configured.
   */
  std::shared_ptr<const profile_t> active_profile();
}  // namespace denbar

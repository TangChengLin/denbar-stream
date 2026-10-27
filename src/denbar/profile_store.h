/**
 * @file src/denbar/profile_store.h
 * @brief Journaled profile replacement without modifying Sunshine credentials or configuration.
 */
#pragma once

// standard includes
#include <filesystem>
#include <functional>
#include <optional>

// local includes
#include "profile.h"
#include "session_policy.h"

namespace denbar {
  /**
   * @brief Public management state; the pending revision is not yet a running configuration.
   */
  struct profile_status_t {
    std::shared_ptr<const profile_t> active;  ///< Immutable startup policy, or absent in upstream mode.
    std::string pending_revision;  ///< Revision awaiting successful startup, empty otherwise.
    bool restart_pending {};  ///< A staged or starting candidate owns configuration admission.
    bool blocked {};  ///< Startup failure prevents transport admission until recovery.
    bool can_apply {};  ///< Idle host or explicit startup-repair ownership permits a validated update.
    std::string error;  ///< Persisted, credential-free failure reason.
  };

  /**
   * @brief Atomic filesystem mutation boundary, also used to inject real transaction failures in tests.
   */
  using profile_writer_t = std::function<std::expected<void, std::string>(const std::filesystem::path &, const std::optional<std::string> &)>;

  /**
   * @brief Replace one file durably through a sibling temporary file, or remove it.
   * @param path Destination, whose parent already exists.
   * @param bytes Replacement bytes; absence removes the destination.
   * @return Success or a diagnostic without file contents.
   */
  std::expected<void, std::string> write_profile_file(const std::filesystem::path &path, const std::optional<std::string> &bytes);

  /**
   * @brief Serialized, idle-only profile transactions with crash recovery and optimistic revisions.
   */
  class profile_store {
  public:
    /**
     * @brief Bind the store to one profile file and an admission authority.
     * @param path Only this file and its journal/status siblings may be changed.
     * @param gate Authority that outlives this store.
     * @param writer Atomic filesystem boundary, defaulting to the production implementation.
     */
    profile_store(std::filesystem::path path, admission_gate &gate, profile_writer_t writer = write_profile_file);
    /**
     * @brief Release configuration ownership when the store shuts down.
     */
    ~profile_store();
    /**
     * @brief Recover the journal and load startup policy before listeners start.
     *
     * @return Startup state.
     */
    profile_status_t recover();
    /**
     * @brief Read management state under the store lock.
     *
     * @return A coherent snapshot.
     */
    profile_status_t status() const;
    /**
     * @brief Validate, compare the running revision and atomically stage an idle-only replacement.
     * @param json Candidate profile document; its old revision is replaced by new_revision.
     * @param expected_revision Revision observed by the management client, empty for initial setup.
     * @param new_revision Fresh server-generated revision.
     * @return New revision or an error; failure never alters the running policy.
     */
    std::expected<std::string, std::string> stage(std::string_view json, std::string_view expected_revision, std::string new_revision);
    /**
     * @brief Confirm actual encoder validation and all listener readiness.
     *
     * @return Durable commit result.
     */
    std::expected<void, std::string> confirm_startup();
    /**
     * @brief Restore previous profile bytes after candidate startup fails and retain a management error.
     * @param reason Credential-free reason; the caller must restart before resuming transports.
     * @return Whether previous bytes were restored; failure keeps the gate closed.
     */
    std::expected<void, std::string> rollback(std::string reason);
    /**
     * @brief Block a failed committed profile while permitting an authenticated replacement of valid stored policy.
     *
     * @param reason Safe startup error.
     */
    void block_startup(std::string reason);

  private:
    struct file_lock;  ///< Process-lifetime OS lock prevents two startups from recovering one journal.
    /**
     * @brief Load and validate the current bytes.
     *
     * @param bytes Optional document.
     */
    void load(const std::optional<std::string> &bytes);
    /**
     * @brief Release the store's matching configuration token.
     */
    void unlock_gate();
    std::filesystem::path path_;  ///< Canonical profile destination selected at startup.
    admission_gate &gate_;  ///< Shared transport/configuration authority.
    profile_writer_t writer_;  ///< Atomic mutation boundary.
    std::unique_ptr<file_lock> file_lock_;  ///< Exclusive ownership of the profile directory transaction.
    mutable std::mutex mutex_;  ///< Protects the complete transaction state.
    std::optional<lease_token_t> token_;  ///< Held through staging and candidate readiness.
    std::optional<std::string> disk_bytes_;  ///< Bytes expected on disk; rejects outside edits.
    std::optional<std::string> previous_;  ///< Byte-exact rollback source, absence means upstream mode.
    std::optional<std::string> journal_bytes_;  ///< Expected journal bytes for outside-edit protection.
    std::optional<profiles_t> profiles_;  ///< Loaded policy collection, never hot-mutated by stage.
    profile_status_t status_;  ///< Current management state.
    bool recovered_ {};  ///< Prevents repeated startup transitions in one process.
    bool candidate_startup_ {};  ///< This process loaded the pending candidate.
    bool repairable_ {};  ///< Valid committed policy failed runtime initialization; management may replace it.
  };
}  // namespace denbar

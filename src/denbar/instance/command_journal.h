/**
 * @file src/denbar/instance/command_journal.h
 * @brief Exclusive Windows instance command receipt and recovery journal.
 */
#pragma once

// standard includes
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

// lib includes
#include <nlohmann/json.hpp>
#include <sqlite3.h>

namespace denbar::instance {
  using json = nlohmann::json;  ///< JSON objects at protocol and storage boundaries.
  using receipt_t = std::function<void(const json &)>;  ///< Emit only the v1 acknowledgement payload.
  using executor_t = std::function<std::string(bool)>;  ///< Reconcile when true, execute once when false. Empty reason means success.
  using pending_command_t = std::function<json()>;  ///< Execute on one serialized policy worker after acknowledging on the gateway.

  /** @brief One gateway dispatches commands. The lease watchdog may also read and commit checkpoints. */
  class command_journal_t {
  public:
    /**
     * @brief Acquire the protected database, failing closed on missing or malformed state.
     * @param path Dedicated instance database outside the media configuration.
     * @param key Separately provisioned 32-byte secret for comparing redeliveries without storing PINs.
     * @param provision Create an empty database only during explicit initial enrollment.
     */
    command_journal_t(const std::filesystem::path &path, std::string key, bool provision = false);

    /**
     * @brief Commit a receipt without waiting for media I/O.
     * @param message Validated and normalized instance command.
     * @param acknowledge Send only after the command is durable.
     * @param execute Policy task owning its input for the lifetime of this receipt.
     * @param conflict Optional synchronous isolation callback. A lost result must not erase a conflict.
     * @return Deferred result. Run returned tasks serially in receive order while the journal is alive.
     */
    pending_command_t accept(const json &message, const receipt_t &acknowledge, executor_t execute, const std::function<void()> &conflict = {});

    /**
     * @brief Persist the business command before acknowledgement and save its result before transmission.
     * @param message Validated v1 command with normalized known payload fields.
     * @param acknowledge Send the receipt immediately after committing the command.
     * @param execute Reconcile unfinished commands without repeating their side effects.
     * @return Result payload, including the original result on redelivery.
     */
    json dispatch(const json &message, const receipt_t &acknowledge, const executor_t &execute);

    /**
     * @brief Look up the most recently persisted command result.
     *
     * @return Its command ID, or an empty string if no command has finished.
     */
    std::string last_completed() const;

    /**
     * @brief Detect any receipt for which no durable result exists.
     * @return True when a disconnected worker or previous process requires reconciliation.
     */
    bool unfinished() const;

    /**
     * @brief Read the last durable lease checkpoint.
     *
     * @return The stored correlation and progress fields, or null if no lease is retained.
     */
    json checkpoint() const;

    /**
     * @brief Commit a non-secret lease checkpoint before any external effect.
     * @param state Allowlisted correlation and progress fields only.
     */
    void checkpoint(const json &state);

  private:
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db_ {nullptr, sqlite3_close};  ///< Exclusively locked database.
    mutable std::mutex storage_;  ///< Guard each statement and its affected-row check, never a network callback.
    std::string key_;  ///< HMAC key held only in the instance process.

    /** @brief Execute a parameterized statement returning at most one text cell. */
    std::optional<std::string> sql(const char *statement, std::initializer_list<std::string> values = {}, bool require_change = false) const;
    /** @brief Authenticate a canonical command payload independently of the transport envelope. */
    std::string mac(const std::string &value) const;
  };
}  // namespace denbar::instance

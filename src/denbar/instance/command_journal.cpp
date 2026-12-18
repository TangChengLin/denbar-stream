/**
 * @file src/denbar/instance/command_journal.cpp
 * @brief Write-ahead business receipts and replay-safe lease checkpoints.
 */
// local includes
#include "command_journal.h"

// standard includes
#include <array>
#include <stdexcept>
#include <utility>

// lib includes
#include <openssl/hmac.h>

namespace denbar::instance {
  std::optional<std::string> command_journal_t::sql(const char *statement, std::initializer_list<std::string> values, bool require_change) const {
    std::lock_guard guard(storage_);
    sqlite3_stmt *raw = nullptr;
    if (sqlite3_prepare_v2(db_.get(), statement, -1, &raw, nullptr) != SQLITE_OK) {
      throw std::runtime_error("journal statement unavailable");
    }
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> query(raw, sqlite3_finalize);
    int index = 1;
    for (const auto &value : values) {
      if (sqlite3_bind_text(raw, index++, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT) != SQLITE_OK) {
        throw std::runtime_error("journal binding failed");
      }
    }
    std::optional<std::string> result;
    auto status = sqlite3_step(raw);
    if (status == SQLITE_ROW) {
      if (sqlite3_column_type(raw, 0) != SQLITE_NULL) {
        result.emplace(reinterpret_cast<const char *>(sqlite3_column_text(raw, 0)), sqlite3_column_bytes(raw, 0));
      }
      status = sqlite3_step(raw);
    }
    if (status != SQLITE_DONE || (require_change && sqlite3_changes(db_.get()) != 1)) {
      throw std::runtime_error("journal unavailable or busy");
    }
    return result;
  }

  std::string command_journal_t::mac(const std::string &value) const {
    std::array<unsigned char, 32> digest {};
    unsigned int length = 0;
    if (!HMAC(EVP_sha256(), key_.data(), static_cast<int>(key_.size()), reinterpret_cast<const unsigned char *>(value.data()), value.size(), digest.data(), &length) || length != digest.size()) {
      throw std::runtime_error("command authentication unavailable");
    }
    return {reinterpret_cast<const char *>(digest.data()), digest.size()};
  }

  command_journal_t::command_journal_t(const std::filesystem::path &path, std::string key, bool provision):
      key_(std::move(key)) {
    if (key_.size() != 32 || (provision && std::filesystem::exists(path))) {
      throw std::runtime_error("invalid instance enrollment");
    }
    sqlite3 *handle = nullptr;
    const auto native = path.u8string();
    const auto status = sqlite3_open_v2(reinterpret_cast<const char *>(native.c_str()), &handle, SQLITE_OPEN_READWRITE | (provision ? SQLITE_OPEN_CREATE : 0) | SQLITE_OPEN_NOFOLLOW, nullptr);
    db_.reset(handle);
    if (status != SQLITE_OK || sql("PRAGMA locking_mode=EXCLUSIVE") != "exclusive") {
      throw std::runtime_error("cannot acquire instance journal");
    }
    sql("PRAGMA synchronous=FULL");
    sql("BEGIN EXCLUSIVE");
    if (provision) {
      sql("CREATE TABLE commands(id TEXT PRIMARY KEY, kind TEXT NOT NULL, session TEXT NOT NULL, tag TEXT NOT NULL, result TEXT, completed INTEGER UNIQUE)");
      sql("CREATE TABLE host(singleton INTEGER PRIMARY KEY CHECK(singleton=1), token TEXT NOT NULL, state TEXT NOT NULL)");
      sql("INSERT INTO host VALUES(1,?,'null')", {mac("denbar-instance-v1")}, true);
    }
    if (sql("PRAGMA quick_check") != "ok" || sql("SELECT token FROM host") != mac("denbar-instance-v1")) {
      throw std::runtime_error("unrecognized instance journal");
    }
    checkpoint();
    last_completed();
    sql("COMMIT");
  }

  std::string command_journal_t::last_completed() const {
    return sql("SELECT id FROM commands WHERE completed IS NOT NULL ORDER BY completed DESC LIMIT 1").value_or("");
  }

  bool command_journal_t::unfinished() const {
    return sql("SELECT id FROM commands WHERE completed IS NULL OR result IS NULL LIMIT 1").has_value();
  }

  json command_journal_t::checkpoint() const {
    return json::parse(sql("SELECT state FROM host").value());
  }

  void command_journal_t::checkpoint(const json &state) {
    sql("UPDATE host SET state=? WHERE singleton=1", {state.dump()}, true);
  }

  json command_journal_t::dispatch(const json &message, const receipt_t &acknowledge, const executor_t &execute) {
    return accept(message, acknowledge, execute)();
  }

  pending_command_t command_journal_t::accept(const json &message, const receipt_t &acknowledge, executor_t execute, const std::function<void()> &conflict) {
    const auto &payload = message.at("payload");
    const auto id = payload.at("commandId").get<std::string>();
    const auto kind = message.at("type").get<std::string>();
    const auto session = payload.value("sessionId", "");
    const auto tag = mac(kind + payload.dump());
    const auto seen = sql("SELECT tag FROM commands WHERE id=?", {id});
    if (seen && *seen != tag) {
      if (conflict) {
        conflict();
      }
      return [id] {
        return json {{"commandId", id}, {"success", false}, {"reason", "command_conflict"}};
      };
    }
    // An interrupted INSERT is either durable or invisible. An interrupted HTTP POST is never repeated.
    if (!seen) {
      sql("INSERT INTO commands(id,kind,session,tag) VALUES(?,?,?,?)", {id, kind, session, tag}, true);
    }
    const bool duplicate_session = kind == "cmd.prepare" && sql("SELECT id FROM commands WHERE kind='cmd.prepare' AND session=? ORDER BY rowid LIMIT 1", {session}) != id;
    if (duplicate_session && conflict) {
      conflict();
    }
    acknowledge({{"commandId", id}});
    return [this, id, duplicate_session, replay = seen.has_value(), execute = std::move(execute)] {
      // A second receipt may be waiting before the original operation has completed.
      if (const auto cached = sql("SELECT result FROM commands WHERE id=?", {id})) {
        return json::parse(*cached);
      }
      const auto reason = duplicate_session ? "session_conflict" : execute(replay);
      json result {{"commandId", id}, {"success", reason.empty()}};
      if (!reason.empty()) {
        result["reason"] = reason;
      }
      sql("UPDATE commands SET result=?, completed=(SELECT COALESCE(MAX(completed),0)+1 FROM commands) WHERE id=? AND result IS NULL", {result.dump(), id}, true);
      return result;
    };
  }
}  // namespace denbar::instance

/**
 * @file src/denbar/profile_store.cpp
 * @brief Recoverable, single-file Denbar configuration transactions.
 */

// standard includes
#include <fstream>
#include <stdexcept>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "profile_store.h"

#ifdef _WIN32
  // lib includes
  #include <windows.h>
#else
  // standard includes
  #include <fcntl.h>
  #include <sys/file.h>
  #include <unistd.h>
#endif

namespace denbar {
  namespace {
    using json = nlohmann::json;  ///< Existing JSON implementation used for the private journal.

    /**
     * @brief Read a bounded regular file, distinguishing absence from I/O errors.
     *
     * @param path Source.
     * @return Exact bytes or absence.
     */
    std::optional<std::string> read(const std::filesystem::path &path) {
      std::error_code error;
      const auto exists = std::filesystem::exists(path, error);
      if (error) {
        throw std::runtime_error("cannot inspect profile file");
      }
      if (!exists) {
        return std::nullopt;
      }
      if (!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path) > 8 * 1024 * 1024) {
        throw std::runtime_error("invalid profile file size or type");
      }
      std::ifstream input(path, std::ios::binary);
      if (!input) {
        throw std::runtime_error("cannot open profile file");
      }
      std::string bytes {std::istreambuf_iterator<char>(input), {}};
      if (input.bad()) {
        throw std::runtime_error("cannot read profile file");
      }
      return bytes;
    }

    /**
     * @brief Require a successful mutation without losing its diagnostic.
     *
     * @param result Writer result.
     */
    void require(std::expected<void, std::string> result) {
      if (!result) {
        throw std::runtime_error(result.error());
      }
    }

    /**
     * @brief Extract a nullable byte document from a private journal.
     *
     * @param value Journal field.
     * @return Exact bytes or absence.
     */
    std::optional<std::string> document(const json &value) {
      if (value.is_null()) {
        return std::nullopt;
      }
      if (!value.is_string()) {
        throw std::runtime_error("invalid transaction document");
      }
      return value.get<std::string>();
    }

    /**
     * @brief Create a private journal with complete rollback bytes.
     *
     * @param phase Recovery phase.
     * @param previous Old bytes.
     * @param candidate New bytes.
     * @param error Persisted failure.
     * @return Journal bytes.
     */
    std::string journal(std::string_view phase, const std::optional<std::string> &previous, const std::optional<std::string> &candidate, std::string_view error = "") {
      return json {{"schemaVersion", 1}, {"phase", phase}, {"previous", previous ? json(*previous) : json(nullptr)}, {"candidate", candidate ? json(*candidate) : json(nullptr)}, {"error", error}}.dump();
    }
  }  // namespace

  /**
   * @brief Kernel-owned exclusive lock; automatic process exit releases ownership.
   */
  struct profile_store::file_lock {
#ifdef _WIN32
    HANDLE handle {INVALID_HANDLE_VALUE};  ///< Exclusive file handle with no sharing.
#else
    int handle {-1};  ///< Advisory process lock on platforms supporting flock.
#endif
    /**
     * @brief Attempt an exclusive lock before any recovery.
     *
     * @param path Lock-file path.
     */
    explicit file_lock(const std::filesystem::path &path) {
#ifdef _WIN32
      handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (handle == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("profile directory is locked or inaccessible");
      }
#else
      handle = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
      if (handle < 0) {
        throw std::runtime_error("profile directory is locked or inaccessible");
      }
      if (::flock(handle, LOCK_EX | LOCK_NB) != 0) {
        ::close(handle);
        handle = -1;
        throw std::runtime_error("profile directory is locked or inaccessible");
      }
#endif
    }

    /**
     * @brief Release the OS lock without deleting another process's lock inode.
     */
    ~file_lock() {
#ifdef _WIN32
      if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
      }
#else
      if (handle >= 0) {
        ::close(handle);
      }
#endif
    }
  };

  std::expected<void, std::string> write_profile_file(const std::filesystem::path &path, const std::optional<std::string> &bytes) {
    if (!bytes) {
      std::error_code error;
      std::filesystem::remove(path, error);
      if (error) {
        return std::unexpected("cannot remove profile transaction file");
      }
      return {};
    }
    const std::filesystem::path temporary = path.native() + std::filesystem::path(".tmp").native();
#ifdef _WIN32
    HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
      return std::unexpected("cannot create profile temporary file");
    }
    BY_HANDLE_FILE_INFORMATION info {};
    DWORD written {};
    const bool success = GetFileInformationByHandle(handle, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                         bytes->size() <= MAXDWORD && WriteFile(handle, bytes->data(), static_cast<DWORD>(bytes->size()), &written, nullptr) &&
                         written == bytes->size() && FlushFileBuffers(handle);
    const bool closed = CloseHandle(handle);
    if (!success || !closed) {
      DeleteFileW(temporary.c_str());
      return std::unexpected("cannot flush profile temporary file");
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      DeleteFileW(temporary.c_str());
      return std::unexpected("cannot replace profile file");
    }
#else
    int handle = ::open(temporary.c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (handle < 0) {
      return std::unexpected("cannot create profile temporary file");
    }
    std::size_t offset = 0;
    while (offset < bytes->size()) {
      const auto written = ::write(handle, bytes->data() + offset, bytes->size() - offset);
      if (written <= 0) {
        break;
      }
      offset += written;
    }
    const bool flushed = offset == bytes->size() && ::fsync(handle) == 0;
    const bool closed = ::close(handle) == 0;
    if (!flushed || !closed || ::rename(temporary.c_str(), path.c_str()) != 0) {
      ::unlink(temporary.c_str());
      return std::unexpected("cannot flush or replace profile file");
    }
    const auto parent = path.parent_path().empty() ? std::filesystem::path(".") : path.parent_path();
    handle = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (handle < 0) {
      return std::unexpected("cannot open profile directory for flush");
    }
    const bool durable = ::fsync(handle) == 0;
    ::close(handle);
    if (!durable) {
      return std::unexpected("cannot flush profile directory");
    }
#endif
    return {};
  }

  profile_store::profile_store(std::filesystem::path path, admission_gate &gate, profile_writer_t writer):
      path_(std::move(path)),
      gate_(gate),
      writer_(std::move(writer)) {}

  profile_store::~profile_store() {
    unlock_gate();
  }

  void profile_store::unlock_gate() {
    if (token_) {
      gate_.end_config_update(*token_);
      token_.reset();
    }
  }

  void profile_store::load(const std::optional<std::string> &bytes) {
    profiles_.reset();
    status_.active.reset();
    if (!bytes) {
      return;
    }
    auto parsed = parse_profiles(*bytes);
    if (!parsed) {
      throw std::runtime_error(parsed.error());
    }
    profiles_ = std::move(*parsed);
    for (const auto &profile : profiles_->profiles) {
      if (profile.id == profiles_->active_profile_id) {
        status_.active = std::make_shared<const profile_t>(profile);
      }
    }
  }

  profile_status_t profile_store::recover() {
    std::lock_guard lock(mutex_);
    if (recovered_) {
      return status_;
    }
    recovered_ = true;
    status_.blocked = true;
    try {
      const auto reservation = gate_.begin_config_update();
      if (!reservation) {
        throw std::runtime_error(reservation.error());
      }
      token_ = *reservation;
      file_lock_ = std::make_unique<file_lock>(path_.native() + std::filesystem::path(".lock").native());
      disk_bytes_ = read(path_);
      if (const auto error = read(path_.string() + ".status")) {
        status_.error = json::parse(*error).at("error").get<std::string>();
      }
      journal_bytes_ = read(path_.string() + ".journal");
      if (journal_bytes_) {
        const auto record = json::parse(*journal_bytes_);
        if (record.at("schemaVersion") != 1 || record.size() != 5) {
          throw std::runtime_error("invalid transaction journal");
        }
        previous_ = document(record.at("previous"));
        const auto candidate = document(record.at("candidate"));
        if (!candidate || candidate == previous_ || !parse_profiles(*candidate) || (previous_ && !parse_profiles(*previous_))) {
          throw std::runtime_error("invalid transaction profiles");
        }
        const auto phase = record.at("phase").get<std::string>();
        if (disk_bytes_ != previous_ && disk_bytes_ != candidate) {
          throw std::runtime_error("profile changed outside transaction; recovery blocked");
        }
        if (phase == "prepared" && disk_bytes_ == candidate) {
          const auto next = journal("trying", previous_, candidate);
          require(writer_(path_.string() + ".journal", next));
          journal_bytes_ = next;
          candidate_startup_ = true;
          status_.restart_pending = true;
          status_.error.clear();
        } else if (phase == "trying" || phase == "rollingBack") {
          status_.error = phase == "rollingBack" ? record.at("error").get<std::string>() : "candidate startup was not confirmed; previous profile restored";
          if (disk_bytes_ == candidate) {
            require(writer_(path_, previous_));
            disk_bytes_ = previous_;
          }
          require(writer_(path_.string() + ".status", json {{"error", status_.error}}.dump()));
          require(writer_(path_.string() + ".journal", std::nullopt));
          journal_bytes_.reset();
        } else if ((phase == "prepared" && disk_bytes_ == previous_) || (phase == "committed" && disk_bytes_ == candidate)) {
          if (phase == "committed") {
            require(writer_(path_.string() + ".status", std::nullopt));
            status_.error.clear();
          }
          require(writer_(path_.string() + ".journal", std::nullopt));
          journal_bytes_.reset();
        } else {
          throw std::runtime_error("invalid transaction phase or profile bytes");
        }
      }
      load(disk_bytes_);
      if (status_.restart_pending) {
        status_.pending_revision = status_.active->revision;
      }
      status_.blocked = false;
    } catch (const json::exception &) {
      status_.error = "invalid profile transaction metadata";
    } catch (const std::exception &error) {
      status_.error = error.what();
    }
    return status_;
  }

  profile_status_t profile_store::status() const {
    std::lock_guard lock(mutex_);
    auto result = status_;
    result.can_apply = recovered_ && file_lock_ && !status_.restart_pending &&
                       (repairable_ || (!status_.blocked && !token_ && gate_.state() == admission_state_e::idle));
    return result;
  }

  void profile_store::block_startup(std::string reason) {
    std::lock_guard lock(mutex_);
    if (!recovered_ || !token_) {
      return;
    }
    status_.blocked = true;
    status_.error = std::move(reason);
    repairable_ = file_lock_ && profiles_ && !journal_bytes_ && !candidate_startup_;
  }

  std::expected<std::string, std::string> profile_store::stage(std::string_view text, std::string_view expected_revision, std::string revision) {
    std::lock_guard lock(mutex_);
    if (!recovered_ || !file_lock_ || (status_.blocked && !repairable_)) {
      return std::unexpected("profile store unavailable");
    }
    if (status_.restart_pending || (token_ && !repairable_)) {
      return std::unexpected("configuration startup or restart pending");
    }
    if ((status_.active ? status_.active->revision : "") != expected_revision) {
      return std::unexpected("revision_conflict");
    }
    auto parsed = parse_profile(text);
    if (!parsed) {
      return std::unexpected(parsed.error());
    }
    parsed->revision = std::move(revision);
    if (parsed->revision == expected_revision || !parse_profile(serialize_profile(*parsed))) {
      return std::unexpected("invalid new profile revision");
    }
    auto next = profiles_.value_or(profiles_t {});
    next.active_profile_id = parsed->id;
    bool replaced = false;
    for (auto &profile : next.profiles) {
      if (profile.id == parsed->id) {
        profile = *parsed;
        replaced = true;
      }
    }
    if (!replaced) {
      next.profiles.push_back(*parsed);
    }
    const auto candidate = serialize_profiles(next);
    if (!parse_profiles(candidate)) {
      return std::unexpected("invalid profile collection");
    }
    if (!token_) {
      const auto reservation = gate_.begin_config_update();
      if (!reservation) {
        return std::unexpected(reservation.error());
      }
      token_ = *reservation;
    }
    try {
      if (read(path_) != disk_bytes_ || read(path_.string() + ".journal") != journal_bytes_) {
        status_.blocked = true;
        repairable_ = false;
        throw std::runtime_error("profile changed outside transaction");
      }
      previous_ = disk_bytes_;
      const auto prepared = journal("prepared", previous_, candidate);
      require(writer_(path_.string() + ".journal", prepared));
      journal_bytes_ = prepared;
      require(writer_(path_, candidate));
      disk_bytes_ = candidate;
      status_.restart_pending = true;
      status_.pending_revision = parsed->revision;
      status_.error.clear();
      status_.blocked = false;
      repairable_ = false;
      return parsed->revision;
    } catch (const std::exception &error) {
      // Never open admission after a writer reports an ambiguous post-rename failure.
      try {
        if (!status_.blocked && read(path_) == disk_bytes_) {
          if (journal_bytes_ && read(path_.string() + ".journal") == journal_bytes_) {
            if (writer_(path_.string() + ".journal", std::nullopt)) {
              journal_bytes_.reset();
            }
          }
          unlock_gate();
        } else {
          status_.blocked = true;
        }
      } catch (...) {
        status_.blocked = true;
      }
      status_.error = error.what();
      return std::unexpected(status_.error);
    }
  }

  std::expected<void, std::string> profile_store::confirm_startup() {
    std::lock_guard lock(mutex_);
    if (!recovered_ || status_.blocked || !token_ || (status_.restart_pending && !candidate_startup_)) {
      return std::unexpected("no confirmable startup");
    }
    try {
      if (read(path_) != disk_bytes_ || read(path_.string() + ".journal") != journal_bytes_) {
        throw std::runtime_error("profile changed during startup");
      }
      if (candidate_startup_) {
        const auto committed = journal("committed", previous_, disk_bytes_);
        require(writer_(path_.string() + ".journal", committed));
        journal_bytes_ = committed;
        // A retained committed marker is safe to clean on the next start, never a rollback.
        status_.error.clear();
        if (writer_(path_.string() + ".status", std::nullopt)) {
          if (writer_(path_.string() + ".journal", std::nullopt)) {
            journal_bytes_.reset();
          }
        } else {
          status_.error = "configuration committed; stale status cleanup failed";
        }
      }
      candidate_startup_ = false;
      status_.restart_pending = false;
      status_.pending_revision.clear();
      unlock_gate();
      return {};
    } catch (const std::exception &error) {
      status_.blocked = true;
      status_.error = error.what();
      return std::unexpected(status_.error);
    }
  }

  std::expected<void, std::string> profile_store::rollback(std::string reason) {
    std::lock_guard lock(mutex_);
    if (!candidate_startup_ || !token_) {
      return std::unexpected("no candidate startup to roll back");
    }
    status_.blocked = true;
    try {
      if (read(path_) != disk_bytes_ || read(path_.string() + ".journal") != journal_bytes_) {
        throw std::runtime_error("profile changed during startup; rollback blocked");
      }
      const auto rolling_back = journal("rollingBack", previous_, disk_bytes_, reason);
      require(writer_(path_.string() + ".journal", rolling_back));
      journal_bytes_ = rolling_back;
      // Once rollback is journaled, only a clean startup may retry recovery. Its
      // immutable candidate bytes must survive partial restoration unchanged.
      candidate_startup_ = false;
      require(writer_(path_, previous_));
      disk_bytes_ = previous_;
      require(writer_(path_.string() + ".status", json {{"error", reason}}.dump()));
      require(writer_(path_.string() + ".journal", std::nullopt));
      journal_bytes_.reset();
      status_.error = std::move(reason);
      status_.restart_pending = false;
      status_.pending_revision.clear();
      candidate_startup_ = false;
      return {};
    } catch (const std::exception &error) {
      status_.error = error.what();
      return std::unexpected(status_.error);
    }
  }
}  // namespace denbar

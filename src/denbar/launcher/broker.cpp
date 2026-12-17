/**
 * @file src/denbar/launcher/broker.cpp
 * @brief Verify the one allowed local title and start it with an ordinary user's primary token.
 */
// local includes
#include "broker.h"

#include "../instance/windows_probe.h"
#include "local_pipe.h"

// standard includes
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <vector>

// lib includes
#include <openssl/evp.h>
#include <windows.h>

// These Win32 APIs require the base HANDLE and token declarations above.
#include <sddl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <userenv.h>
#include <wtsapi32.h>

namespace denbar::instance {
  namespace {
    namespace fs = std::filesystem;
    using handle_t = std::unique_ptr<void, decltype(&CloseHandle)>;  ///< Owned Windows object.
    using memory_t = std::unique_ptr<void, decltype(&LocalFree)>;  ///< LocalAlloc storage.

    /** @brief Reject each failed precondition without revealing local paths, identities or commands. */
    void require(bool condition) {
      if (!condition) {
        throw std::runtime_error("game unavailable");
      }
    }

    /** @brief Resolve the operating system's protected Program Files root, never an environment override. */
    fs::path programs() {
      PWSTR raw {};
      require(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &raw)));
      std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(raw, CoTaskMemFree);
      return path.get();
    }

    /** @brief Match an ordinary non-admin token to the enrolled user and current physical console. */
    void check_user(HANDLE token, PSID expected) {
      alignas(TOKEN_USER) std::array<unsigned char, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> user {};
      DWORD bytes {}, session {};
      TOKEN_ELEVATION_TYPE type {};
      TOKEN_ELEVATION elevation {};
      require(GetTokenInformation(token, TokenUser, user.data(), user.size(), &bytes) && EqualSid(expected, reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid) && GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &bytes) && type == TokenElevationTypeDefault && GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &bytes) && !elevation.TokenIsElevated && GetTokenInformation(token, TokenSessionId, &session, sizeof(session), &bytes) && session == WTSGetActiveConsoleSessionId() && session != 0);
    }

    /** @brief Reject reparse points and ordinary-user modification or replacement at every path component. */
    void protected_file(const fs::path &path, HANDLE user) {
      const auto base = programs();
      require(path.is_absolute() && !path.lexically_relative(base).empty() && *path.lexically_relative(base).begin() != L"..");
      HANDLE raw {};
      require(DuplicateToken(user, SecurityImpersonation, &raw));
      handle_t impersonation(raw, CloseHandle);
      for (auto current = path; current != base; current = current.parent_path()) {
        const auto attributes = GetFileAttributesW(current.c_str());
        require(attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT) && current != current.parent_path());
        constexpr DWORD fields = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
        DWORD size {};
        GetFileSecurityW(current.c_str(), fields, nullptr, 0, &size);
        require(size > 0 && size <= 65536);
        std::vector<unsigned char> descriptor(size);
        require(GetFileSecurityW(current.c_str(), fields, descriptor.data(), size, &size));
        GENERIC_MAPPING mapping {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
        alignas(PRIVILEGE_SET) std::array<unsigned char, 1024> privileges {};
        DWORD length = privileges.size(), granted {};
        BOOL allowed {};
        require(AccessCheck(descriptor.data(), impersonation.get(), MAXIMUM_ALLOWED, &mapping, reinterpret_cast<PRIVILEGE_SET *>(privileges.data()), &length, &granted, &allowed));
        require(allowed && !(granted & (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA | FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER)));
      }
    }

    /** @brief Hold the exact approved file against replacement while checking the SHA-256 and starting it. */
    handle_t verified_image(const fs::path &path, const std::string &expected) {
      const auto raw = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
      require(raw != INVALID_HANDLE_VALUE);
      handle_t file(raw, CloseHandle);
      std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> hash(EVP_MD_CTX_new(), EVP_MD_CTX_free);
      require(hash && EVP_DigestInit_ex(hash.get(), EVP_sha256(), nullptr) == 1);
      std::array<unsigned char, 65536> data {};
      DWORD bytes {};
      do {
        require(ReadFile(file.get(), data.data(), data.size(), &bytes, nullptr) && EVP_DigestUpdate(hash.get(), data.data(), bytes) == 1);
      } while (bytes);
      std::array<unsigned char, 32> digest {};
      unsigned int size {};
      require(EVP_DigestFinal_ex(hash.get(), digest.data(), &size) == 1 && size == digest.size());
      std::string actual;
      for (const auto byte : digest) {
        actual += std::format("{:02X}", byte);
      }
      require(actual == fingerprint(expected));
      return file;
    }

    /** @brief Require the immediate launching parent to be the exact managed media image in this console. */
    bool media_parent(DWORD child, const fs::path &media) {
      const auto raw = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
      require(raw != INVALID_HANDLE_VALUE);
      handle_t snapshot(raw, CloseHandle);
      PROCESSENTRY32W entry {};
      entry.dwSize = sizeof(entry);
      if (!Process32FirstW(snapshot.get(), &entry)) {
        return false;
      }
      do {
        if (entry.th32ProcessID == child) {
          handle_t parent(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ParentProcessID), CloseHandle);
          std::array<wchar_t, 32768> image {};
          DWORD size = image.size();
          return parent && QueryFullProcessImageNameW(parent.get(), 0, image.data(), &size) && !_wcsicmp(image.data(), media.c_str()) && media_running(media);
        }
      } while (Process32NextW(snapshot.get(), &entry));
      return false;
    }

    /** @brief Verify both sides of the local launch and keep the original process handle until cleanup. */
    class broker_t {
    public:
      /** @brief Parse the protected account SID once, before building any access descriptor. */
      explicit broker_t(const std::string &sid):
          sid_(sid) {
        PSID raw {};
        require(sid.starts_with("S-1-5-21-") && sid.find_first_not_of("S0123456789-") == sid.npos && ConvertStringSidToSidA(sid.c_str(), &raw));
        expected_.reset(raw);
      }

      /** @brief Load one administrator-installed version with no scripts or command-line fields. */
      std::string verify() {
        HANDLE raw {};
        require(WTSQueryUserToken(WTSGetActiveConsoleSessionId(), &raw));
        user_.reset(raw);
        check_user(user_.get(), expected_.get());
        const auto base = programs() / L"denbar-instance";
        const auto file = base / L"game.json";
        protected_file(file, user_.get());
        protected_file(base / L"denbar-launcher.exe", user_.get());
        const auto manifest = read_json(file);
        const auto relative = manifest.at("relativeExe").get<std::string>();
        const auto version = manifest.at("version").get<std::string>();
        require(manifest.size() == 4 && manifest.at("gameId") == "LAB_GAME_01" && !version.empty() && version.size() <= 128 && version.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._+-") == version.npos && game_path(relative));
        image_ = programs() / fs::path(std::u8string(relative.begin(), relative.end()));
        protected_file(image_, user_.get());
        pinned_ = verified_image(image_, manifest.at("sha256"));
        return version;
      }

      /** @brief Create one local, outbound-only pipe. An old permit is never reset for a repeated arm. */
      bool arm(const permit_t &permit) {
        if (pipe_ || process_ || !ulid(permit.session) || !ulid(permit.generation) || permit.generation == state_.generation || permit.expires <= utc_ms()) {
          return false;
        }
        try {
          require(verify() == permit.version);
          PSECURITY_DESCRIPTOR raw {};
          const auto acl = "D:P(A;;GA;;;SY)(A;;GR;;;" + sid_ + ")";
          require(ConvertStringSecurityDescriptorToSecurityDescriptorA(acl.c_str(), SDDL_REVISION_1, &raw, nullptr));
          memory_t descriptor(raw, LocalFree);
          SECURITY_ATTRIBUTES security {sizeof(SECURITY_ATTRIBUTES), raw, FALSE};
          const auto pipe = CreateNamedPipeW(game_pipe, PIPE_ACCESS_OUTBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 128, 0, 0, &security);
          require(pipe != INVALID_HANDLE_VALUE);
          pipe_.reset(pipe);
          state_ = {game_phase_e::waiting, permit.generation};
          expiry_ = permit.expires;
          closing_ = false;
          return true;
        } catch (...) {
          return false;
        }
      }

      /** @brief A connection can start exactly one verified executable. No path or bytes come from the client. */
      void start(ULONG pid) {
        require(pid != 0);
        launcher_.reset(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
        HANDLE raw {};
        require(launcher_ && OpenProcessToken(launcher_.get(), TOKEN_QUERY, &raw));
        handle_t token(raw, CloseHandle);
        check_user(token.get(), expected_.get());
        check_user(user_.get(), expected_.get());
        std::array<wchar_t, 32768> path {};
        DWORD length = path.size();
        const auto expected = programs() / L"denbar-instance" / L"denbar-launcher.exe";
        const auto deployment = read_json(program_data() / "DenbarStream" / "deployment.json");
        const auto install = deployment.at("installRoot").get<std::string>();
        const auto media = fs::path(std::u8string(install.begin(), install.end())) / "denbar-stream.exe";
        require(QueryFullProcessImageNameW(launcher_.get(), 0, path.data(), &length) && !_wcsicmp(path.data(), expected.c_str()) && media_parent(pid, media));
        void *environment {};
        require(CreateEnvironmentBlock(&environment, user_.get(), FALSE));
        std::unique_ptr<void, decltype(&DestroyEnvironmentBlock)> env(environment, DestroyEnvironmentBlock);
        STARTUPINFOW startup {};
        startup.cb = sizeof(startup);
        wchar_t desktop[] = L"winsta0\\default";
        startup.lpDesktop = desktop;
        PROCESS_INFORMATION process {};
        require(utc_ms() < expiry_ && WaitForSingleObject(launcher_.get(), 0) == WAIT_TIMEOUT);
        auto program = L"\"" + image_.native() + L"\"";
        require(CreateProcessAsUserW(user_.get(), image_.c_str(), program.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT, env.get(), image_.parent_path().c_str(), &startup, &process));
        CloseHandle(process.hThread);
        process_.reset(process.hProcess);
        state_.pid = process.dwProcessId;
        FILETIME creation {}, exit {}, kernel {}, user {};
        require(GetProcessTimes(process_.get(), &creation, &exit, &kernel, &user));
        state_.created = (static_cast<std::uint64_t>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
        state_.phase = game_phase_e::running;
      }

      /** @brief Observe by handle even after launcher exit. No control callback runs on the media thread. */
      game_state_t observe() {
        try {
          if (state_.phase == game_phase_e::waiting) {
            require(utc_ms() < expiry_);
            if (!ConnectNamedPipe(pipe_.get(), nullptr)) {
              const auto error = GetLastError();
              if (error == ERROR_PIPE_LISTENING) {
                return state_;
              }
              require(error == ERROR_PIPE_CONNECTED);
            } else {
              // In nonblocking mode a successful call can just mean the server started listening.
              return state_;
            }
            ULONG pid {};
            require(GetNamedPipeClientProcessId(pipe_.get(), &pid));
            start(pid);
          }
          if (state_.phase == game_phase_e::running) {
            state_.launcher_alive = WaitForSingleObject(launcher_.get(), 0) == WAIT_TIMEOUT;
            const auto result = WaitForSingleObject(process_.get(), 0);
            require(result == WAIT_TIMEOUT || result == WAIT_OBJECT_0);
            if (result == WAIT_OBJECT_0) {
              DWORD code {};
              require(GetExitCodeProcess(process_.get(), &code));
              state_.exit_code = code;
              state_.phase = game_phase_e::exited;
              pipe_.reset();
            }
          }
        } catch (...) {
          state_.phase = game_phase_e::failed;
          pipe_.reset();
        }
        return state_;
      }

      /** @brief Freeze pending starts immediately. Request a graceful exit only when explicitly safe. */
      bool freeze(std::string_view generation, bool stop) {
        if (generation != state_.generation) {
          return false;
        }
        if (!process_) {
          pipe_.reset();
          pinned_.reset();
          state_.phase = game_phase_e::failed;
          return true;
        }
        const auto evidence = observe();
        if (evidence.phase == game_phase_e::exited) {
          process_.reset();
          pinned_.reset();
          launcher_.reset();
          return true;
        }
        if (stop && !closing_ && evidence.launcher_alive && evidence.phase == game_phase_e::running) {
          const close_request_t close {evidence.created, evidence.pid};
          DWORD written {};
          closing_ = WriteFile(pipe_.get(), &close, sizeof(close), &written, nullptr) && written == sizeof(close);
        }
        return false;
      }

    private:
      std::string sid_;  ///< Enrolled guest account, read from trusted configuration.
      memory_t expected_ {nullptr, LocalFree};  ///< Parsed security identifier.
      handle_t user_ {nullptr, CloseHandle};  ///< Verified WTS primary token.
      handle_t pipe_ {nullptr, CloseHandle};  ///< First and only local pipe instance.
      handle_t pinned_ {nullptr, CloseHandle};  ///< Prevent replacement of the checked executable.
      handle_t launcher_ {nullptr, CloseHandle};  ///< The media-spawned launcher.
      handle_t process_ {nullptr, CloseHandle};  ///< Exact game handle, independent of the launcher.
      fs::path image_;  ///< Fixed approved image path.
      std::int64_t expiry_ {};  ///< Absolute start deadline.
      game_state_t state_;  ///< Single launch generation and real process evidence.
      bool closing_ {};  ///< Avoid duplicate WM_CLOSE requests.
    };
  }  // namespace

  std::string installed_game(const std::string &sid) {
    try {
      return broker_t(sid).verify();
    } catch (...) {
      return {};
    }
  }

  game_port_t windows_game(const std::string &sid) {
    auto broker = std::make_shared<broker_t>(sid);
    return {[broker](const permit_t &permit) {
              return broker->arm(permit);
            },
            [broker] {
              return broker->observe();
            },
            [broker](std::string_view generation, bool stop) {
              return broker->freeze(generation, stop);
            }};
  }
}  // namespace denbar::instance

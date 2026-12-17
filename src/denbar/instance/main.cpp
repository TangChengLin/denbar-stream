/**
 * @file src/denbar/instance/main.cpp
 * @brief Standalone denbar-instance service, separate from the Sunshine media worker.
 */
// local includes
#include "gateway.h"
#include "lease.h"
#include "windows_probe.h"

// standard includes
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <thread>

// lib includes
#include <openssl/rand.h>
#include <windows.h>

namespace denbar::instance {
  namespace {
    using namespace std::chrono_literals;
    namespace fs = std::filesystem;
    std::stop_source shutdown;  ///< Service stop control, never shared with media workers.

    /** @brief Prevent test peers from reading the installed service identity. */
    fs::path directory() {
#ifdef DENBAR_TEST_PEER
      return fs::current_path();
#else
      return program_data() / "DenbarInstance";
#endif
    }

    /** @brief Resolve a UTF-8 path only from the protected local deployment. */
    fs::path deployment_path(const json &deployment, const char *field) {
      const auto bytes = deployment.at(field).get<std::string>();
      return fs::path(std::u8string(bytes.begin(), bytes.end()));
    }

    /** @brief Resolve the current management credential locally without sending anything during registration. */
    request_t management(const json &settings) {
      return [&settings](const std::string &method, const std::string &target, const json &body, const std::string &token) -> reply_t {
        const auto deployment = read_json(program_data() / "DenbarStream" / "deployment.json");
        const auto account = read_json(deployment_path(deployment, "configRoot") / "denbar-management.json");
        return loopback(settings.at("managementSha256"), account.at("username"), account.at("password"))(method, target, body, token);
      };
    }

    /** @brief Create a secret once in a protected, pre-provisioned directory, or load the existing one. */
    std::string journal_key(bool provision) {
      const auto path = directory() / "journal.key";
      std::string key(32, '\0');
      if (provision) {
        if (fs::exists(directory() / "commands.db") || RAND_bytes(reinterpret_cast<unsigned char *>(key.data()), key.size()) != 1) {
          throw std::runtime_error("cannot enroll instance");
        }
        std::unique_ptr<void, decltype(&CloseHandle)> file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr), CloseHandle);
        DWORD written {};
        if (file.get() == INVALID_HANDLE_VALUE || !WriteFile(file.get(), key.data(), key.size(), &written, nullptr) || written != key.size() || !FlushFileBuffers(file.get())) {
          throw std::runtime_error("cannot protect instance key");
        }
      } else {
        std::ifstream input(path, std::ios::binary);
        if (!input.read(key.data(), key.size()) || input.peek() != EOF) {
          throw std::runtime_error("unavailable instance key");
        }
      }
      return key;
    }

    /** @brief Publish the most recent completed sample without blocking heartbeat delivery. */
    struct sample_t {
      std::mutex lock;  ///< Protects the timestamp, evidence and telemetry.
      std::chrono::steady_clock::time_point at {};  ///< Local monotonic sample time.
      json health;  ///< No fabricated GPU data on probe failure.
      bool passed {};  ///< Current readiness independent of process liveness.

      /** @brief Refuse stale evidence even when a driver or desktop probe hangs. */
      bool fresh() const {
        return std::chrono::steady_clock::now() - at < 10s;
      }
    };

    /** @brief Wait for a bounded interval, interruptible by a service stop. */
    void pause(std::stop_token stop, std::chrono::milliseconds duration) {
      std::condition_variable_any wake;
      std::mutex lock;
      std::unique_lock guard(lock);
      wake.wait_for(guard, stop, duration, [] {
        return false;
      });
    }

    /** @brief Keep expensive GPU, local HTTPS and capture checks off the gateway worker. */
    void sample_host(std::stop_token stop, const json &settings, sample_t &sample) {
      while (!stop.stop_requested()) {
        json health;
        bool passed = false;
        try {
#ifdef DENBAR_TEST_PEER
          if (!fs::exists(directory() / "pause-health")) {
            health = {{"sunshineRunning", true}, {"clientConnected", false}, {"gpuTemperatureC", 52}, {"gpuUtilizationPercent", 11}};
          }
          (void) settings;
#else
          const auto gpu = gpu_sample();
          const auto deployment = read_json(program_data() / "DenbarStream" / "deployment.json");
          const auto running = media_running(deployment_path(deployment, "installRoot") / "denbar-stream.exe");
          if (!gpu.is_null()) {
            health = {{"sunshineRunning", running}, {"clientConnected", false}, {"gpuTemperatureC", gpu.at("gpuTemperatureC")}, {"gpuUtilizationPercent", gpu.at("gpuUtilizationPercent")}};
          }
          if (running && !health.is_null()) {
            local_media_client_t media(management(settings));
            const auto state = media.observe();
            health["clientConnected"] = state.at("connected").get<bool>();
            passed = state.at("hostId") == settings.at("hostId") && state.at("encrypted") == true && state.at("idle") == true && state.at("persistent") == true &&
                     state.at("desktop") == true && state.at("inputReady") == true && state.at("inputsIdle") == true &&
                     state.at("appId") == "0" && state.at("pairingIdle") == true && media.clients().empty() &&
                     gpu.at("gpuModel") == settings.at("gpuModel") && console_ready(settings.at("userSid"));
          }
#endif
        } catch (const std::exception &) {
          // An unreadable active stream is unknown, not a confirmed disconnect.
          health = nullptr;
        }
        {
          std::lock_guard guard(sample.lock);
          sample.health = std::move(health);
          sample.passed = passed;
          sample.at = std::chrono::steady_clock::now();
        }
        pause(stop, 1s);
      }
    }

    /** @brief Use only the provisioned host's WSS destination and credentials. */
    void run(std::stop_token stop) {
      const auto root = directory();
      const auto [host, port] = gateway(read_json(root / "role.json"));
#ifdef DENBAR_TEST_PEER
      if (host != "127.0.0.1") {
        throw std::invalid_argument("test peer is restricted to loopback");
      }
#endif
      command_journal_t journal(root / "commands.db", journal_key(false));
      const auto settings = read_json(root / "instance.json");
      json inventory {{"instanceVersion", "0.1.0"}};
      for (const auto field : {"assetId", "privateIp", "gpuModel"}) {
        const auto value = settings.at(field).get<std::string>();
        if (value.empty() || value.find_first_not_of(" \r\n\t") == std::string::npos) {
          throw std::invalid_argument("missing host inventory");
        }
        inventory[field] = value;
      }
      if (!unicast(inventory.at("privateIp").get<std::string>()) || settings.at("desktopVersion").get<std::string>().empty()) {
        throw std::invalid_argument("invalid host inventory");
      }
      inventory["games"] = json::array({{{"gameId", "LAB_DESKTOP"}, {"version", settings.at("desktopVersion")}}});
      sample_t sample;
      // No v1 field can switch this authority on. Only a separately agreed lab adapter may negotiate it.
      lab_t authority;
      local_media_client_t media(management(settings));
      const auto boot = new_id();
      lease_t lease(journal, media, authority, [&] {
        std::lock_guard guard(sample.lock);
        const bool ready = sample.fresh() && sample.passed;
        return host_t {settings.at("assetId"), boot, settings.at("hostId"), settings.at("privateIp"), settings.at("mediaSha256"),
                       settings.at("boxSource"), settings.at("tester"), settings.at("desktopVersion"), "", ready, ready, ready, ready, false};
      });
      std::jthread worker([&](std::stop_token token) {
        sample_host(token, settings, sample);
      });
      connection_t connection {root, host, port, inventory, [&] {
                                 std::lock_guard guard(sample.lock);
                                 return sample.fresh() ? sample.health : json(nullptr);
                               },
                               [&] {
                                 std::lock_guard guard(sample.lock);
                                 return sample.fresh() && sample.passed && journal.checkpoint().is_null();
                               },
                               [&](const json &frame, bool replay) {
                                 return lease.execute(frame, replay);
                               }};
      std::mt19937 rng(std::random_device {}());
      int delay = 1;
      while (!stop.stop_requested()) {
        bool registered = false;
        try {
          serve(connection, journal, stop, registered);
        } catch (const std::exception &) {
          // Neither wire payloads nor exception text may cross the service logging boundary.
        }
        if (registered) {
          delay = 1;
        }
        pause(stop, std::chrono::milliseconds(std::uniform_int_distribution<int>(delay * 900, std::min(30000, delay * 1100))(rng)));
        delay = std::min(delay * 2, 30);
      }
    }

#ifndef DENBAR_TEST_PEER
    SERVICE_STATUS_HANDLE service {};  ///< SCM status channel for this process.

    /** @brief Publish the instance service lifecycle independently of stream readiness. */
    void status(DWORD state, DWORD error = NO_ERROR) {
      SERVICE_STATUS info {};
      info.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
      info.dwCurrentState = state;
      info.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
      info.dwWin32ExitCode = error;
      info.dwWaitHint = state == SERVICE_STOP_PENDING ? 15000 : 0;
      SetServiceStatus(service, &info);
    }

    /** @brief Ask both the gateway and sampler to stop without modifying external trust. */
    void WINAPI control(DWORD code) {
      if (code == SERVICE_CONTROL_STOP || code == SERVICE_CONTROL_SHUTDOWN) {
        status(SERVICE_STOP_PENDING);
        shutdown.request_stop();
      }
    }

    /** @brief Enter the Windows service dispatcher. */
    void WINAPI service_main(DWORD, LPWSTR *) {
      service = RegisterServiceCtrlHandlerW(L"denbar-instance", control);
      if (!service) {
        return;
      }
      status(SERVICE_RUNNING);
      try {
        run(shutdown.get_token());
        status(SERVICE_STOPPED);
      } catch (...) {
        status(SERVICE_STOPPED, ERROR_INVALID_DATA);
      }
    }
#endif
  }  // namespace
}  // namespace denbar::instance

/** @brief Service entry, explicit journal enrollment and read-only role preflight. */
int main(int argc, char **argv) {
  using namespace denbar::instance;
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--check-role") {
      gateway(read_json(directory() / "role.json"));
      std::cout << "instanceUrl valid\n";
      return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--enroll") {
      command_journal_t journal(directory() / "commands.db", journal_key(true), true);
      return 0;
    }
#ifdef DENBAR_TEST_PEER
    if (argc == 1) {
      run(denbar::instance::shutdown.get_token());
      return 0;
    }
#else
    if (argc == 2 && std::string_view(argv[1]) == "--capture-probe") {
      return capture_probe() ? 0 : 1;
    }
    if (argc == 1) {
      wchar_t name[] = L"denbar-instance";
      SERVICE_TABLE_ENTRYW table[] {{name, service_main}, {nullptr, nullptr}};
      return StartServiceCtrlDispatcherW(table) ? 0 : 1;
    }
#endif
  } catch (...) {
    std::cerr << "Instance initialization failed\n";
  }
  return 1;
}

/**
 * @file src/denbar/instance/main.cpp
 * @brief Standalone denbar-instance service, separate from the Sunshine media worker.
 */
// local includes
#include "gateway.h"
#include "lease.h"
#include "residue.h"
#include "windows_probe.h"

// standard includes
#include <atomic>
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

#ifdef DENBAR_TEST_PEER
  // local includes
  #include "simulator.h"
#endif

#ifdef DENBAR_LAB_GAME
  // local includes
  #include "../launcher/broker.h"
#endif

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

#ifdef DENBAR_TEST_PEER
    /** @brief Even a leftover journal in the test directory grants no access to an installed media service. */
    request_t management(const json &) {
      return [](const std::string &, const std::string &, const json &, const std::string &) -> reply_t {
        throw std::runtime_error("test peer cannot access installed credentials");
      };
    }
#else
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
#endif

    /** @brief Create a secret once in a protected, pre-provisioned directory, or load the existing one. */
    std::string journal_key(bool provision, bool simulated = false) {
      const auto path = directory() / (simulated ? "v1-simulator.key" : "journal.key");
      std::string key(32, '\0');
      if (provision) {
        if (fs::exists(directory() / (simulated ? "v1-simulator.db" : "commands.db")) || RAND_bytes(reinterpret_cast<unsigned char *>(key.data()), key.size()) != 1) {
          throw std::runtime_error("cannot enroll instance");
        }
        const auto raw = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (raw == INVALID_HANDLE_VALUE) {
          throw std::runtime_error("cannot create instance key");
        }
        std::unique_ptr<void, decltype(&CloseHandle)> file(raw, CloseHandle);
        DWORD written {};
        if (!WriteFile(file.get(), key.data(), key.size(), &written, nullptr) || written != key.size() || !FlushFileBuffers(file.get())) {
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
      host_t observed;  ///< Independent evidence, including residual state during cleanup.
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

    /** @brief Reconnect the same enrolled identity with bounded backoff, even after short-lived registrations. */
    void connect_gateway(const connection_t &connection, command_journal_t &journal, std::stop_token stop, const std::function<void()> &disconnected) {
      std::mt19937 rng(std::random_device {}());
      int delay = 1;
      while (!stop.stop_requested()) {
        bool registered = false;
        const auto started = std::chrono::steady_clock::now();
        try {
          serve(connection, journal, stop, registered);
        } catch (const std::exception &) {
          // Neither wire payloads nor exception text may cross the service logging boundary.
        }
        disconnected();
        if (registered && std::chrono::steady_clock::now() - started >= 15s) {
          delay = 1;
        }
        const auto wait = std::chrono::milliseconds(std::uniform_int_distribution<int>(delay * 900, std::min(30000, delay * 1100))(rng));
        pause(stop, wait);
        delay = std::min(delay * 2, 30);
      }
    }

#ifdef DENBAR_TEST_PEER
    /** @brief Run only the published v1 simulator in its own directory, without deployment or media access. */
    void simulate_v1(bool enroll, std::stop_token stop) {
      const auto root = directory();
      const auto identity = load_identity(root / "role.json");
      if (identity.game != "simulator-game" || fs::exists(root / "commands.db") || fs::exists(root / "instance.json")) {
        throw std::invalid_argument("expected a dedicated simulator role");
      }
      const json owner {{"assetId", identity.asset}, {"privateIp", identity.address}, {"authority", identity.authority}, {"hostSha256", identity.host_digest}, {"rootSha256", identity.root_digest}};
      command_journal_t journal(root / "v1-simulator.db", journal_key(enroll, true), enroll);
      if (enroll) {
        simulator_t::enroll(journal, owner);
        return;
      }
      simulator_t policy(journal, owner);
      const json inventory {{"assetId", identity.asset}, {"privateIp", identity.address}, {"gpuModel", "Synthetic GPU"}, {"instanceVersion", DENBAR_INSTANCE_VERSION}, {"games", json::array({{{"gameId", identity.game}, {"version", "v1"}}})}};
      // Model host faults only in the loopback binary. No settings or process controls are read from the network.
      std::atomic_bool media {false};
      std::atomic_bool reporting {false};
      std::atomic_bool passed {false};
      const auto sample = [&] {
        try {
          if (fs::exists(root / "stop-peer")) {
            shutdown.request_stop();
            return;
          }
          if (fs::exists(root / "probe-unavailable")) {
            throw std::runtime_error("simulated observation unavailable");
          }
          const bool running = !fs::exists(root / "media-stopped");
          const bool healthy = running && !fs::exists(root / "legacy-trust") && !fs::exists(root / "no-console") && !fs::exists(root / "unwritable");
          // Dropping only the health notification must not produce a competing self-check failure.
          media.store(running);
          reporting.store(!fs::exists(root / "pause-health"));
          passed.store(healthy);
        } catch (const std::exception &) {
          passed.store(false);
          reporting.store(false);
        }
      };
      sample();
      std::jthread worker([&](std::stop_token token) {
        while (!token.stop_requested() && !stop.stop_requested()) {
          pause(token, 100ms);
          sample();
        }
      });
      const auto check = [&] {
        return policy.ready() && passed.load();
      };
      connection_t connection {identity, inventory, [&] {
                                 return reporting.load() ? json {{"sunshineRunning", media.load()}, {"clientConnected", false}, {"gpuTemperatureC", 52}, {"gpuUtilizationPercent", 11}} : json(nullptr);
                               },
                               check,
                               [&](const json &frame, bool replay) {
                                 if (fs::exists(root / "slow-command")) {
                                   pause(stop, 2600ms);
                                 }
                                 // Withhold new assignments during silence while allowing the original session to end.
                                 return policy.execute(frame, replay, [&] {
                                   return check() && (frame.at("type") != "cmd.prepare" || reporting.load());
                                 });
                               },
                               [&] {
                                 policy.quarantine();
                               }};
      connect_gateway(connection, journal, stop, [&] {
        if (journal.unfinished()) {
          policy.quarantine();
        }
      });
    }
#endif

    /** @brief Keep expensive GPU, local HTTPS and capture checks off the gateway worker. */
    void sample_host(std::stop_token stop, const json &settings, const host_t &enrollment, sample_t &sample) {
      while (!stop.stop_requested()) {
        auto observed = enrollment;
        json health;
        bool passed = false;
        try {
#ifdef DENBAR_TEST_PEER
          // Only the isolated peer can simulate a local service stop without installing SCM entries.
          if (fs::exists(directory() / "stop-peer")) {
            shutdown.request_stop();
            return;
          }
          if (!fs::exists(directory() / "pause-health")) {
            health = {{"sunshineRunning", true}, {"clientConnected", false}, {"gpuTemperatureC", 52}, {"gpuUtilizationPercent", 11}};
          }
          (void) settings;
#else
          const auto gpu = gpu_sample();
          const auto deployment = read_json(program_data() / "DenbarStream" / "deployment.json");
          const auto running = media_running(deployment_path(deployment, "installRoot") / "denbar-stream.exe");
          observed.media_running = running;
          if (!gpu.is_null()) {
            health = {{"sunshineRunning", running}, {"clientConnected", false}, {"gpuTemperatureC", gpu.at("gpuTemperatureC")}, {"gpuUtilizationPercent", gpu.at("gpuUtilizationPercent")}};
          }
          if (running && !health.is_null()) {
            local_media_client_t media(management(settings));
            const auto state = media.observe();
            health["clientConnected"] = state.at("connected").get<bool>();
            observed.telemetry = gpu.at("gpuModel") == settings.at("gpuModel") && has_address(observed.address);
            observed.input_ready = state.at("inputReady") == true && state.at("inputInitialized") == true;
            observed.clean = residue_free(settings.value("residueRoots", json(nullptr)));
            const auto digest = fingerprint(observed.certificate);
            const bool available = observed.telemetry && observed.input_ready && observed.clean &&
                                   !digest.empty() && state.at("mediaSha256") == digest && observed.matches_ports(state) &&
                                   state.at("hostId") == settings.at("hostId") && state.at("encrypted") == true && state.at("idle") == true && state.at("persistent") == true &&
                                   state.at("desktop") == true && state.at("inputsIdle") == true && state.at("connected") == false &&
                                   state.at("appId") == "0" && state.at("streams") == 0 && state.at("pairingIdle") == true && media.clients().empty();
            observed.captured = available && console_ready(settings.at("userSid"));
            passed = observed.captured;
          }
#endif
        } catch (const std::exception &) {
          // An unreadable active stream is unknown, not a confirmed disconnect.
          health = nullptr;
          observed = enrollment;
        }
        {
          std::lock_guard guard(sample.lock);
          sample.health = std::move(health);
          sample.observed = std::move(observed);
          sample.passed = passed;
          sample.at = std::chrono::steady_clock::now();
        }
        pause(stop, 1s);
      }
    }

    /** @brief Use only the provisioned host's WSS destination and credentials. */
    void run(std::stop_token stop) {
      const auto root = directory();
      const auto identity = load_identity(root / "role.json");
      command_journal_t journal(root / "commands.db", journal_key(false));
      const auto settings = read_json(root / "instance.json");
      json inventory {{"instanceVersion", DENBAR_INSTANCE_VERSION}};
      for (const auto field : {"assetId", "privateIp", "gpuModel"}) {
        const auto value = settings.at(field).get<std::string>();
        if (value.empty() || value.find_first_not_of(" \r\n\t") == std::string::npos) {
          throw std::invalid_argument("missing host inventory");
        }
        inventory[field] = value;
      }
      if (inventory.at("assetId") != identity.asset || inventory.at("privateIp") != identity.address || settings.at("desktopVersion").get<std::string>().empty()) {
        throw std::invalid_argument("invalid host inventory");
      }
      inventory["games"] = json::array({{{"gameId", "LAB_DESKTOP"}, {"version", settings.at("desktopVersion")}}});
      std::string version;
#ifdef DENBAR_LAB_GAME
      const auto sid = settings.at("userSid").get<std::string>();
      auto games = windows_game(sid);
      version = installed_game(sid);
      if (!version.empty()) {
        inventory["games"].push_back({{"gameId", "LAB_GAME_01"}, {"version", version}});
      }
#endif
      sample_t sample;
      // No v1 field can switch this authority on. Only a separately agreed lab adapter may negotiate it.
      lab_t authority;
      local_media_client_t media(management(settings));
      host_t enrollment {settings.at("assetId"), new_id(), settings.value("hostId", ""), settings.at("privateIp"), settings.value("mediaSha256", ""), settings.value("boxSource", ""), settings.value("tester", ""), settings.at("desktopVersion"), version};
      enrollment.enroll_ports(settings);
      lease_t lease(journal, media, authority, [&] {
        std::lock_guard guard(sample.lock);
        return sample.fresh() ? sample.observed : enrollment;
      });
#ifdef DENBAR_LAB_GAME
      lease.attach_game(games);
#endif
      std::jthread worker([&](std::stop_token token) {
        sample_host(token, settings, enrollment, sample);
      });
      // Keep the lease clock running during DNS, TLS, registration and reconnect backoff.
      std::mutex policy;
      std::atomic_bool eligible {lease.available()};
      std::chrono::steady_clock::time_point last_sample {};
      bool attested = false;
      std::jthread watchdog([&](std::stop_token token) {
        while (!token.stop_requested()) {
          auto interval = 250ms;
          {
            std::lock_guard guard(policy);
            std::chrono::steady_clock::time_point at;
            {
              std::lock_guard snapshot(sample.lock);
              at = sample.at;
            }
            if (authority.negotiated && at != last_sample) {
              last_sample = at;
              attested = lease.announce();
            }
            if (!lease.available() && !lease.poll()) {
              interval = 1000ms;
            }
            eligible.store(lease.available() && (!authority.negotiated || attested));
          }
          pause(token, interval);
        }
      });
      const auto check = [&] {
        std::lock_guard guard(sample.lock);
        return sample.fresh() && sample.passed && eligible.load();
      };
      connection_t connection {identity, inventory, [&] {
                                 std::lock_guard guard(sample.lock);
                                 return sample.fresh() ? sample.health : json(nullptr);
                               },
                               check,
                               [&](const json &frame, bool replay) {
                                 std::lock_guard guard(policy);
#ifdef DENBAR_TEST_PEER
                                 // Keep the policy worker busy while the loopback gateway redelivers a command.
                                 if (fs::exists(root / "slow-command")) {
                                   pause(stop, 2600ms);
                                 }
#endif
                                 const auto reason = lease.execute(frame, replay);
                                 eligible.store(lease.available() && (!authority.negotiated || attested));
                                 return reason;
                               }};
      connect_gateway(connection, journal, stop, [&] {
        std::lock_guard guard(policy);
        if (authority.negotiated) {
          lease.disconnected();
        }
        eligible.store(lease.available());
        attested = false;
        last_sample = {};
      });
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

/**
 * @brief Service entry, explicit journal enrollment and read-only role preflight.
 *
 * @param argc Argument count including the program name.
 * @param argv Program name and optional local diagnostic or enrollment switch.
 * @return Zero on success, or one if initialization or the requested check fails.
 */
int main(int argc, char **argv) {
  using namespace denbar::instance;
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--check-role") {
      load_identity(directory() / "role.json");
      std::cout << "instanceUrl valid\n";
      return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--enroll") {
      load_identity(directory() / "role.json");
      command_journal_t journal(directory() / "commands.db", journal_key(true), true);
      return 0;
    }
#ifdef DENBAR_TEST_PEER
    if (argc == 2 && (std::string_view(argv[1]) == "--enroll-v1" || std::string_view(argv[1]) == "--simulate-v1")) {
      simulate_v1(std::string_view(argv[1]) == "--enroll-v1", denbar::instance::shutdown.get_token());
      return 0;
    }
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

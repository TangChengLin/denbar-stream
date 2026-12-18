/**
 * @file src/denbar/instance/windows_probe.h
 * @brief Windows console, capture, GPU and active media process checks.
 */
#pragma once

// local includes
#include "local_media_client.h"

namespace denbar::instance {
  /**
   * @brief Read an isolated, bounded JSON document without logging its contents.
   *
   * @param path Local configuration file.
   * @return The validated JSON document.
   */
  json read_json(const std::filesystem::path &path);
  /**
   * @brief Locate the system-wide protected deployment root independently of the current directory.
   *
   * @return The Windows common application data directory.
   */
  std::filesystem::path program_data();
  /**
   * @brief Run in the expected ordinary console account and acquire a real DXGI desktop frame.
   *
   * @return True only after acquiring a frame from the default input desktop.
   */
  bool capture_probe();
  /**
   * @brief Run the capture child as the logged-in user, verifying the expected account SID.
   *
   * @param sid Enrolled ordinary user's security identifier.
   * @return True when the probe succeeds in the same active console session.
   */
  bool console_ready(const std::string &sid);
  /**
   * @brief Inspect the active console for the managed media process.
   *
   * @param image Expected executable from the deployment record.
   * @return True if exactly one matching process is running.
   */
  bool media_running(const std::filesystem::path &image);
  /**
   * @brief Check the enrolled address against preferred IPv4 addresses of active local adapters.
   *
   * @param ip Enrolled media IPv4 address.
   * @return True if an active adapter owns that preferred address.
   */
  bool has_address(const std::string &ip);
  /**
   * @brief Read host GPU telemetry through NVML.
   *
   * @return GPU model, temperature and utilization, or null when unavailable.
   */
  json gpu_sample();
}  // namespace denbar::instance

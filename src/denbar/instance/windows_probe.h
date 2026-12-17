/**
 * @file src/denbar/instance/windows_probe.h
 * @brief Windows console, capture, GPU and active media process checks.
 */
#pragma once

// local includes
#include "local_media_client.h"

namespace denbar::instance {
  /** @brief Read an isolated, bounded JSON document without logging its contents. */
  json read_json(const std::filesystem::path &path);
  /** @brief Locate the system-wide protected deployment root independently of the current directory. */
  std::filesystem::path program_data();
  /** @brief Run in the expected ordinary console account and acquire a real DXGI desktop frame. */
  bool capture_probe();
  /** @brief Run the capture child as the logged-in user, verifying the expected account SID. */
  bool console_ready(const std::string &sid);
  /** @brief Return true only for the actual managed media executable at the expected path. */
  bool media_running(const std::filesystem::path &image);
  /** @brief Check the enrolled address against preferred IPv4 addresses of active local adapters. */
  bool has_address(const std::string &ip);
  /** @brief Read NVIDIA GPU identity, degrees Celsius and utilization, or null on any error. */
  json gpu_sample();
}  // namespace denbar::instance

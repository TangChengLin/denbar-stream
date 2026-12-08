/**
 * @file src/denbar/windows_identity.h
 * @brief Windows SCM and media identities shared by the service wrapper and media process.
 */
#pragma once

namespace denbar {
  inline constexpr char windows_service_name[] = "denbar-stream";  ///< SCM registration and display name.
  inline constexpr wchar_t windows_media_filename[] = L"denbar-stream.exe";  ///< Active-console executable and NVIDIA application name.
}  // namespace denbar

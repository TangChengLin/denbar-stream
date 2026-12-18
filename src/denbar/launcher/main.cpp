/**
 * @file src/denbar/launcher/main.cpp
 * @brief Non-elevated media entry for the single isolated title. No arguments or client payloads.
 */
// local includes
#include "local_pipe.h"

// standard includes
#include <memory>

// lib includes
#include <windows.h>

// The shell interfaces below use the base Windows types.
#include <shlobj.h>

namespace {
  using service_t = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;  ///< Read-only SCM handle.
  using kernel_object_t = std::unique_ptr<void, decltype(&CloseHandle)>;  ///< Launcher-local kernel object.

  /** @brief Only the running SCM service may offer launch authorization. */
  DWORD service_pid() {
    service_t scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
    if (!scm) {
      return 0;
    }
    service_t service(OpenServiceW(scm.get(), L"denbar-instance", SERVICE_QUERY_STATUS), CloseServiceHandle);
    SERVICE_STATUS_PROCESS status {};
    DWORD bytes {};
    if (!service || !QueryServiceStatusEx(service.get(), SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status), sizeof(status), &bytes) || status.dwCurrentState != SERVICE_RUNNING) {
      return 0;
    }
    return status.dwProcessId;
  }

  /** @brief Allow a short interval for paired-client verification to finish after native pairing. */
  kernel_object_t approved_pipe() {
    const auto service = service_pid();
    const auto deadline = GetTickCount64() + 5000;
    while (service && GetTickCount64() < deadline) {
      const auto raw = CreateFileW(denbar::instance::game_pipe, GENERIC_READ, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
      if (raw != INVALID_HANDLE_VALUE) {
        kernel_object_t pipe(raw, CloseHandle);
        ULONG server {};
        if (GetNamedPipeServerProcessId(raw, &server) && server == service && service_pid() == service) {
          return pipe;
        }
        break;
      }
      if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        break;
      }
      Sleep(50);
    }
    return {nullptr, CloseHandle};
  }

  /** @brief Limit WM_CLOSE to top-level windows of the verified process in this user's desktop. */
  BOOL CALLBACK close_window(HWND window, LPARAM target) {
    DWORD pid {};
    GetWindowThreadProcessId(window, &pid);
    if (pid == static_cast<DWORD>(target)) {
      PostMessageW(window, WM_CLOSE, 0, 0);
    }
    return TRUE;
  }

  /** @brief Match process creation time immediately before a requested graceful shutdown. */
  bool request_close(const denbar::instance::close_request_t &request) {
    kernel_object_t process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, request.pid), CloseHandle);
    FILETIME creation {}, exit {}, kernel {}, user {};
    if (!process || request.reserved || !GetProcessTimes(process.get(), &creation, &exit, &kernel, &user) || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT) {
      return false;
    }
    const auto actual = (static_cast<std::uint64_t>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
    return actual == request.created && EnumWindows(close_window, request.pid);
  }
}  // namespace

/**
 * @brief Only the registered service can supply a launch. Never run a fallback program.
 *
 * @param argc Argument count, which must include only the program name.
 * @return Zero after a normal broker disconnect, or one when validation or control fails.
 */
int main(int argc, char **) {
  using namespace denbar::instance;
  if (argc != 1 || IsUserAnAdmin()) {
    return 1;
  }
  const auto pipe = approved_pipe();
  if (!pipe) {
    return 1;
  }
  close_request_t request {};
  DWORD count {};
  while (ReadFile(pipe.get(), &request, sizeof(request), &count, nullptr)) {
    if (count != sizeof(request) || !request_close(request)) {
      return 1;
    }
  }
  return GetLastError() == ERROR_BROKEN_PIPE ? 0 : 1;
}

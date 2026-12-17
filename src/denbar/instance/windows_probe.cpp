/**
 * @file src/denbar/instance/windows_probe.cpp
 * @brief Sample actual Windows host evidence on a worker separate from signaling and media.
 */
// local includes
#include "windows_probe.h"

// standard includes
#include <array>
#include <bit>
#include <fstream>

// lib includes
#include <winsock2.h>
#include <ws2tcpip.h>

// The IP Helper adapter structures require the Winsock 2 declarations above.
#include <d3d11.h>
#include <dxgi1_2.h>
#include <iphlpapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <userenv.h>
#include <windows.h>
#include <wrl/client.h>
#include <wtsapi32.h>

namespace denbar::instance {
  namespace {
    using handle_t = std::unique_ptr<void, decltype(&CloseHandle)>;  ///< RAII ownership of a process or token.

    /** @brief Impersonation is never used to launch an administrative game session. */
    bool ordinary_user(HANDLE token) {
      TOKEN_ELEVATION_TYPE type {};
      DWORD bytes {};
      return GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &bytes) && type == TokenElevationTypeDefault &&
             !IsUserAnAdmin();
    }
  }  // namespace

  json read_json(const std::filesystem::path &path) {
    const auto size = std::filesystem::file_size(path);
    if (size > 65536) {
      throw std::runtime_error("oversized configuration");
    }
    std::string text(size, '\0');
    std::ifstream file(path, std::ios::binary);
    if (!file.read(text.data(), static_cast<std::streamsize>(size)) || file.peek() != EOF) {
      throw std::runtime_error("configuration unavailable");
    }
    return decode(text);
  }

  std::filesystem::path program_data() {
    PWSTR raw {};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &raw))) {
      throw std::runtime_error("system data unavailable");
    }
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(raw, CoTaskMemFree);
    return path.get();
  }

  bool capture_probe() {
    using Microsoft::WRL::ComPtr;
    HANDLE raw {};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) {
      return false;
    }
    handle_t token(raw, CloseHandle);
    if (!ordinary_user(token.get())) {
      return false;
    }
    std::unique_ptr<std::remove_pointer_t<HDESK>, decltype(&CloseDesktop)> desktop(OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS), CloseDesktop);
    std::array<wchar_t, 64> name {};
    DWORD length {};
    if (!desktop || !GetUserObjectInformationW(desktop.get(), UOI_NAME, name.data(), sizeof(name), &length) || _wcsicmp(name.data(), L"Default") != 0) {
      return false;
    }
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIOutput> output;
    ComPtr<IDXGIOutput1> display;
    ComPtr<IDXGIOutputDuplication> duplication;
    ComPtr<IDXGIResource> frame;
    DXGI_OUTDUPL_FRAME_INFO info {};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->EnumOutputs(0, &output)) || FAILED(output.As(&display)) || FAILED(display->DuplicateOutput(device.Get(), &duplication)) || FAILED(duplication->AcquireNextFrame(800, &info, &frame))) {
      return false;
    }
    return SUCCEEDED(duplication->ReleaseFrame()) && frame && info.LastPresentTime.QuadPart != 0;
  }

  bool console_ready(const std::string &sid) {
    const auto session = WTSGetActiveConsoleSessionId();
    HANDLE raw {};
    if (session == 0xffffffff || !WTSQueryUserToken(session, &raw)) {
      return false;
    }
    handle_t token(raw, CloseHandle);
    alignas(TOKEN_USER) std::array<unsigned char, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> user {};
    DWORD size {};
    LPSTR text {};
    if (!GetTokenInformation(token.get(), TokenUser, user.data(), user.size(), &size) || !ConvertSidToStringSidA(reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid, &text)) {
      return false;
    }
    std::unique_ptr<char, decltype(&LocalFree)> name(text, LocalFree);
    std::array<wchar_t, 32768> image {};
    if (sid != name.get() || !GetModuleFileNameW(nullptr, image.data(), image.size())) {
      return false;
    }
    void *environment {};
    if (!CreateEnvironmentBlock(&environment, token.get(), FALSE)) {
      return false;
    }
    std::unique_ptr<void, decltype(&DestroyEnvironmentBlock)> env(environment, DestroyEnvironmentBlock);
    STARTUPINFOW startup {};
    startup.cb = sizeof(startup);
    wchar_t desktop[] = L"winsta0\\default";
    startup.lpDesktop = desktop;
    PROCESS_INFORMATION process {};
    wchar_t command[] = L"denbar-instance.exe --capture-probe";
    if (!CreateProcessAsUserW(token.get(), image.data(), command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, env.get(), nullptr, &startup, &process)) {
      return false;
    }
    CloseHandle(process.hThread);
    handle_t child(process.hProcess, CloseHandle);
    if (WaitForSingleObject(child.get(), 3000) != WAIT_OBJECT_0) {
      TerminateProcess(child.get(), 1);
      return false;
    }
    DWORD code {};
    return GetExitCodeProcess(child.get(), &code) && code == 0 && WTSGetActiveConsoleSessionId() == session;
  }

  bool media_running(const std::filesystem::path &image) {
    const auto raw = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (raw == INVALID_HANDLE_VALUE) {
      return false;
    }
    handle_t snapshot(raw, CloseHandle);
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot.get(), &entry)) {
      return false;
    }
    unsigned count {};
    do {
      if (_wcsicmp(entry.szExeFile, L"denbar-stream.exe") == 0) {
        handle_t process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID), CloseHandle);
        std::array<wchar_t, 32768> actual {};
        DWORD size = actual.size();
        DWORD session {};
        if (!process || !QueryFullProcessImageNameW(process.get(), 0, actual.data(), &size) || _wcsicmp(actual.data(), image.c_str()) || !ProcessIdToSessionId(entry.th32ProcessID, &session) || session != WTSGetActiveConsoleSessionId()) {
          return false;
        }
        ++count;
      }
    } while (Process32NextW(snapshot.get(), &entry));
    return count == 1 && GetLastError() == ERROR_NO_MORE_FILES;
  }

  bool has_address(const std::string &ip) {
    IN_ADDR expected {};
    if (!unicast(ip) || ip.starts_with("127.") || InetPtonA(AF_INET, ip.c_str(), &expected) != 1) {
      return false;
    }
    constexpr auto flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;
    ULONG size {};
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &size) != ERROR_BUFFER_OVERFLOW || !size || size > 1024 * 1024) {
      return false;
    }
    std::vector<unsigned char> data(size);
    auto *adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(data.data());
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, adapter, &size) != NO_ERROR) {
      return false;
    }
    for (; adapter; adapter = adapter->Next) {
      if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
        continue;
      }
      for (auto *entry = adapter->FirstUnicastAddress; entry; entry = entry->Next) {
        const auto *address = reinterpret_cast<sockaddr_in *>(entry->Address.lpSockaddr);
        if (entry->DadState == IpDadStatePreferred && address && address->sin_family == AF_INET && address->sin_addr.s_addr == expected.s_addr) {
          return true;
        }
      }
    }
    return false;
  }

  json gpu_sample() {
    // Load only the NVIDIA driver API installed in System32, never search the game directory.
    std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> library(LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), FreeLibrary);
    if (!library) {
      return nullptr;
    }
    const auto load = [&]<typename F>(const char *symbol) {
      return std::bit_cast<F>(GetProcAddress(library.get(), symbol));
    };
    const auto init = load.operator()<int (*)()>("nvmlInit_v2");
    const auto shutdown = load.operator()<int (*)()>("nvmlShutdown");
    const auto device = load.operator()<int (*)(unsigned, void **)>("nvmlDeviceGetHandleByIndex_v2");
    const auto name = load.operator()<int (*)(void *, char *, unsigned)>("nvmlDeviceGetName");
    const auto temperature = load.operator()<int (*)(void *, unsigned, unsigned *)>("nvmlDeviceGetTemperature");
    const auto utilization = load.operator()<int (*)(void *, unsigned *)>("nvmlDeviceGetUtilizationRates");
    if (!init || !shutdown || !device || !name || !temperature || !utilization || init() != 0) {
      return nullptr;
    }
    unsigned degrees {};
    std::array<unsigned, 2> rates {};
    std::array<char, 128> model {};
    void *gpu {};
    const bool ok = !device(0, &gpu) && !name(gpu, model.data(), model.size()) && !temperature(gpu, 0, &degrees) && !utilization(gpu, rates.data());
    shutdown();
    if (!ok || !model.front() || model.back() != 0 || rates[0] > 100) {
      return nullptr;
    }
    return {{"gpuModel", model.data()}, {"gpuTemperatureC", degrees}, {"gpuUtilizationPercent", rates[0]}};
  }
}  // namespace denbar::instance

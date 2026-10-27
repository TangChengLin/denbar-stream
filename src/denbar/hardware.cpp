/**
 * @file src/denbar/hardware.cpp
 * @brief Read actual Windows graphics and oneVPL implementation identities.
 */
// standard includes
#include <format>

// local includes
#include "hardware.h"

#ifdef _WIN32
  // lib includes
  #include <d3d11.h>
  #include <dxgi1_2.h>
extern "C" {
  #include <libavcodec/avcodec.h>
  #include <libavutil/hwcontext_qsv.h>
}

  // local includes
  #include "../platform/windows/utf_utils.h"
  #include "../utility.h"

namespace denbar {
  device_identity_t query_device_identity(ID3D11Device *device) {
    if (!device) {
      return {};
    }
    IDXGIDevice *dxgi {};
    if (FAILED(device->QueryInterface(IID_IDXGIDevice, reinterpret_cast<void **>(&dxgi)))) {
      return {};
    }
    auto release_dxgi = util::fail_guard([&] {
      dxgi->Release();
    });
    IDXGIAdapter *adapter {};
    if (FAILED(dxgi->GetAdapter(&adapter))) {
      return {};
    }
    auto release_adapter = util::fail_guard([&] {
      adapter->Release();
    });
    IDXGIAdapter1 *adapter1 {};
    if (FAILED(adapter->QueryInterface(IID_IDXGIAdapter1, reinterpret_cast<void **>(&adapter1)))) {
      return {};
    }
    auto release_adapter1 = util::fail_guard([&] {
      adapter1->Release();
    });
    DXGI_ADAPTER_DESC1 desc {};
    if (FAILED(adapter1->GetDesc1(&desc))) {
      return {};
    }
    return {utf_utils::to_utf8(desc.Description), std::format("{:08x}:{:08x}", static_cast<unsigned>(desc.AdapterLuid.HighPart), desc.AdapterLuid.LowPart), (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0};
  }

  bool is_qsv_hardware(unsigned implementation) {
    switch (MFX_IMPL_BASETYPE(implementation)) {
      case MFX_IMPL_HARDWARE:
      case MFX_IMPL_HARDWARE2:
      case MFX_IMPL_HARDWARE3:
      case MFX_IMPL_HARDWARE4:
        return true;
      default:
        return false;
    }
  }

  bool query_qsv_hardware(const AVCodecContext *context) {
    if (!context || !context->hw_frames_ctx) {
      return false;
    }
    const auto *frames = reinterpret_cast<const AVHWFramesContext *>(context->hw_frames_ctx->data);
    if (!frames->device_ctx || frames->device_ctx->type != AV_HWDEVICE_TYPE_QSV || !frames->device_ctx->hwctx) {
      return false;
    }
    const auto *qsv = static_cast<const AVQSVDeviceContext *>(frames->device_ctx->hwctx);
    mfxIMPL implementation {};
    return qsv->session && MFXQueryIMPL(qsv->session, &implementation) == MFX_ERR_NONE && is_qsv_hardware(implementation);
  }
}  // namespace denbar
#endif

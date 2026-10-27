/**
 * @file src/denbar/hardware.h
 * @brief Device observations independent of requested profile values.
 */
#pragma once

// standard includes
#include <string>

#ifdef _WIN32
struct ID3D11Device;
struct AVCodecContext;
#endif

namespace denbar {
  /**
   * @brief Identity queried from a created graphics device.
   */
  struct device_identity_t {
    std::string adapter;  ///< Actual adapter description.
    std::string adapter_id;  ///< Runtime LUID, never a configuration label.
    bool hardware {};  ///< DXGI adapter is not software.
  };

#ifdef _WIN32
  /**
   * @brief Query the adapter owned by an actual D3D11 device.
   * @param device Borrowed device, or null.
   * @return Observed identity; empty on failure.
   */
  device_identity_t query_device_identity(ID3D11Device *device);
  /**
   * @brief Recognize explicit hardware implementation values returned by oneVPL.
   * @param implementation MFXQueryIMPL result, including optional interface flags.
   * @return True only for an explicit hardware implementation.
   */
  bool is_qsv_hardware(unsigned implementation);
  /**
   * @brief Query the successful encoder's QSV hardware frame session.
   * @param context Open FFmpeg codec context.
   * @return True only after a successful hardware implementation query.
   */
  bool query_qsv_hardware(const AVCodecContext *context);
#endif
}  // namespace denbar

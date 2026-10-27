/**
 * @file tests/unit/test_denbar_hardware.cpp
 * @brief Verify observed Windows hardware identity and explicit QSV implementations.
 */
// test includes
#include "../tests_common.h"

#ifdef _WIN32
  // lib includes
  #include <d3d11.h>
  #include <mfxvideo.h>

  // local includes
  #include "src/denbar/hardware.h"
  #include "src/utility.h"

TEST(DenbarHardware, OnlyExplicitHardwareImplementationsAreAccepted) {
  for (const auto value : {MFX_IMPL_HARDWARE, MFX_IMPL_HARDWARE2, MFX_IMPL_HARDWARE3, MFX_IMPL_HARDWARE4}) {
    EXPECT_TRUE(denbar::is_qsv_hardware(value));
    EXPECT_TRUE(denbar::is_qsv_hardware(value | MFX_IMPL_VIA_D3D11));
  }
  for (const auto value : {MFX_IMPL_AUTO, MFX_IMPL_SOFTWARE, MFX_IMPL_AUTO_ANY, MFX_IMPL_HARDWARE_ANY}) {
    EXPECT_FALSE(denbar::is_qsv_hardware(value));
  }
  EXPECT_FALSE(denbar::query_qsv_hardware(nullptr));
}

TEST(DenbarHardware, MissingDeviceHasNoInventedIdentity) {
  const auto identity = denbar::query_device_identity(nullptr);
  EXPECT_TRUE(identity.adapter.empty());
  EXPECT_TRUE(identity.adapter_id.empty());
  EXPECT_FALSE(identity.hardware);
}

TEST(DenbarHardware, ActualWarpDeviceIsObservedButNeverClassifiedAsHardware) {
  ID3D11Device *device {};
  ASSERT_TRUE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)));
  auto cleanup = util::fail_guard([&] {
    device->Release();
  });
  const auto identity = denbar::query_device_identity(device);
  EXPECT_FALSE(identity.adapter.empty());
  EXPECT_FALSE(identity.adapter_id.empty());
  EXPECT_FALSE(identity.hardware);
}
#endif

// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_DEVICES_CLOCK_DRIVERS_RK_CLK_RK_CLK_H_
#define SRC_DEVICES_CLOCK_DRIVERS_RK_CLK_RK_CLK_H_

#include <fidl/fuchsia.hardware.clockimpl/cpp/driver/fidl.h>
#include <lib/driver/component/cpp/driver_base.h>
#include <lib/driver/metadata/cpp/metadata_server.h>
#include <lib/driver/mmio/cpp/mmio.h>
#include <lib/zx/result.h>

namespace rk_clk {

// Clock IDs match include/dt-bindings/clock/rk3588-cru.h from u-boot-kedge2.
inline constexpr uint32_t kHclkEmmc = 312;
inline constexpr uint32_t kAclkEmmc = 313;
inline constexpr uint32_t kCclkEmmc = 314;
inline constexpr uint32_t kBclkEmmc = 315;
inline constexpr uint32_t kTmclkEmmc = 316;

class RkClk : public fdf::DriverBase, public fdf::WireServer<fuchsia_hardware_clockimpl::ClockImpl> {
 public:
  RkClk(fdf::DriverStartArgs start_args, fdf::UnownedSynchronizedDispatcher dispatcher)
      : fdf::DriverBase("rk-clk", std::move(start_args), std::move(dispatcher)) {}

  zx::result<> Start() override;

  void Enable(fuchsia_hardware_clockimpl::wire::ClockImplEnableRequest* request, fdf::Arena& arena,
              EnableCompleter::Sync& completer) override;
  void Disable(fuchsia_hardware_clockimpl::wire::ClockImplDisableRequest* request,
               fdf::Arena& arena, DisableCompleter::Sync& completer) override;
  void IsEnabled(fuchsia_hardware_clockimpl::wire::ClockImplIsEnabledRequest* request,
                 fdf::Arena& arena, IsEnabledCompleter::Sync& completer) override;
  void SetRate(fuchsia_hardware_clockimpl::wire::ClockImplSetRateRequest* request,
               fdf::Arena& arena, SetRateCompleter::Sync& completer) override;
  void QuerySupportedRate(
      fuchsia_hardware_clockimpl::wire::ClockImplQuerySupportedRateRequest* request,
      fdf::Arena& arena, QuerySupportedRateCompleter::Sync& completer) override;
  void GetRate(fuchsia_hardware_clockimpl::wire::ClockImplGetRateRequest* request,
               fdf::Arena& arena, GetRateCompleter::Sync& completer) override;
  void SetInput(fuchsia_hardware_clockimpl::wire::ClockImplSetInputRequest* request,
                fdf::Arena& arena, SetInputCompleter::Sync& completer) override;
  void GetNumInputs(fuchsia_hardware_clockimpl::wire::ClockImplGetNumInputsRequest* request,
                    fdf::Arena& arena, GetNumInputsCompleter::Sync& completer) override;
  void GetInput(fuchsia_hardware_clockimpl::wire::ClockImplGetInputRequest* request,
                fdf::Arena& arena, GetInputCompleter::Sync& completer) override;
  void GetClockProperties(fdf::Arena& arena, GetClockPropertiesCompleter::Sync& completer) override;

  void handle_unknown_method(
      fidl::UnknownMethodMetadata<fuchsia_hardware_clockimpl::ClockImpl> metadata,
      fidl::UnknownMethodCompleter::Sync& completer) override {
    FDF_LOG(ERROR, "Unexpected clockimpl FIDL call: 0x%lx", metadata.method_ordinal);
  }

 private:
  void HiwordWrite(uint32_t offset, uint32_t clr, uint32_t set);
  zx_status_t Gate(uint32_t bit, bool enable);
  zx_status_t EnableClk(uint32_t id);
  zx_status_t DisableClk(uint32_t id);
  zx_status_t SetRateHz(uint32_t id, uint64_t hz);
  zx::result<uint64_t> GetRateHz(uint32_t id);
  zx_status_t ApplyEmmcAssignedClocks();

  std::optional<fdf::MmioBuffer> cru_;
  fdf::ServerBindingGroup<fuchsia_hardware_clockimpl::ClockImpl> bindings_;
  fidl::ClientEnd<fuchsia_driver_framework::NodeController> child_;
  fdf_metadata::MetadataServer<fuchsia_hardware_clockimpl::ClockIdsMetadata>
      clock_ids_metadata_server_;
  fdf_metadata::MetadataServer<fuchsia_hardware_clockimpl::InitMetadata>
      clock_init_metadata_server_;
};

}  // namespace rk_clk

#endif  // SRC_DEVICES_CLOCK_DRIVERS_RK_CLK_RK_CLK_H_

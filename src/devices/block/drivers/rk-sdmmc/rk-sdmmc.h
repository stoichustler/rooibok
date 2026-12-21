// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_DEVICES_BLOCK_DRIVERS_RK_SDMMC_RK_SDMMC_H_
#define SRC_DEVICES_BLOCK_DRIVERS_RK_SDMMC_RK_SDMMC_H_

#include <fidl/fuchsia.boot.metadata/cpp/fidl.h>
#include <fidl/fuchsia.hardware.clock/cpp/wire.h>
#include <fidl/fuchsia.hardware.sdhci/cpp/driver/fidl.h>
#include <fidl/fuchsia.hardware.sdmmc/cpp/fidl.h>
#include <fidl/fuchsia.hardware.sdmmc/cpp/wire.h>
#include <lib/driver/component/cpp/driver_base.h>
#include <lib/driver/metadata/cpp/metadata_server.h>
#include <lib/driver/mmio/cpp/mmio.h>
#include <lib/driver/platform-device/cpp/pdev.h>
#include <lib/zx/bti.h>
#include <lib/zx/interrupt.h>

namespace rk_sdmmc {

// DFv2 fuchsia.hardware.sdhci provider for Rockchip dwcmshc (RK3588 eMMC).
// Same shape as aml-sdmmc: bind pdev VID/PID/DID, map MMIO, offer sdhci.Service.
class RkSdmmc : public fdf::DriverBase, public fdf::WireServer<fuchsia_hardware_sdhci::Device> {
 public:
  RkSdmmc(fdf::DriverStartArgs start_args, fdf::UnownedSynchronizedDispatcher dispatcher)
      : fdf::DriverBase("rk-sdmmc", std::move(start_args), std::move(dispatcher)) {}

  zx::result<> Start() override;

  void GetInterrupt(fdf::Arena& arena, GetInterruptCompleter::Sync& completer) override;
  void GetSdhciMmio(fdf::Arena& arena, GetSdhciMmioCompleter::Sync& completer) override;
  void GetCqhciMmio(fdf::Arena& arena, GetCqhciMmioCompleter::Sync& completer) override;
  void GetBti(GetBtiRequestView request, fdf::Arena& arena,
              GetBtiCompleter::Sync& completer) override;
  void GetBaseClock(fdf::Arena& arena, GetBaseClockCompleter::Sync& completer) override;
  void GetQuirks(fdf::Arena& arena, GetQuirksCompleter::Sync& completer) override;
  void HwReset(fdf::Arena& arena, HwResetCompleter::Sync& completer) override;
  void VendorConfigureBus(VendorConfigureBusRequestView request, fdf::Arena& arena,
                          VendorConfigureBusCompleter::Sync& completer) override;
  void VendorPerformTuning(VendorPerformTuningRequestView request, fdf::Arena& arena,
                           VendorPerformTuningCompleter::Sync& completer) override;

 private:
  uint32_t VendorArea1() const;
  zx_status_t WaitInternalClockStable();
  zx_status_t WaitDllLocked(uint32_t* lock_value);
  zx_status_t SetCclk(uint32_t frequency_hz);
  zx_status_t SetTiming(fuchsia_hardware_sdmmc::wire::SdmmcTiming timing);

  fdf::PDev pdev_;
  std::optional<fdf::MmioBuffer> mmio_;
  fidl::WireSyncClient<fuchsia_hardware_clock::Clock> cclk_;
  fuchsia_hardware_sdmmc::wire::SdmmcTiming timing_ =
      fuchsia_hardware_sdmmc::wire::SdmmcTiming::kLegacy;
  zx::bti bti_;
  zx::interrupt irq_;
  fdf::ServerBindingGroup<fuchsia_hardware_sdhci::Device> bindings_;
  fdf_metadata::MetadataServer<fuchsia_hardware_sdmmc::SdmmcMetadata> metadata_server_;
  fdf_metadata::MetadataServer<fuchsia_boot_metadata::PartitionMap> partition_map_metadata_server_;
  fidl::ClientEnd<fuchsia_driver_framework::NodeController> child_;
};

}  // namespace rk_sdmmc

#endif  // SRC_DEVICES_BLOCK_DRIVERS_RK_SDMMC_RK_SDMMC_H_

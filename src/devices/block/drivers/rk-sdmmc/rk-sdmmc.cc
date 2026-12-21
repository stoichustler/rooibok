// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "rk-sdmmc.h"

#include <lib/driver/component/cpp/driver_export.h>
#include <lib/driver/component/cpp/node_add_args.h>
#include <lib/zx/clock.h>
#include <lib/zx/time.h>
#include <zircon/status.h>

namespace rk_sdmmc {
namespace {

// kedge2 drivers/mmc/host/sdhci-of-dwcmshc.c
constexpr uint32_t kSdhciClockControl = 0x2c;
constexpr uint16_t kInternalClockEnable = 1u << 0;
constexpr uint16_t kInternalClockStable = 1u << 1;
constexpr uint16_t kSdClockEnable = 1u << 2;

constexpr uint32_t kSdhciHostControl1 = 0x28;
constexpr uint16_t kHighSpeedEnable = 1u << 2;
constexpr uint32_t kSdhciHostControl2 = 0x3e;
constexpr uint16_t kUhsModeMask = 0x7;
constexpr uint16_t kUhsSdr12 = 0;
constexpr uint16_t kUhsSdr25 = 1;
constexpr uint16_t kUhsSdr50 = 2;
constexpr uint16_t kUhsSdr104 = 3;
constexpr uint16_t kUhsDdr50 = 4;
constexpr uint16_t kDwcmshcHs400 = 7;

constexpr uint32_t kVendorArea1 = 0xe8;
constexpr uint32_t kVendorArea1Mask = 0xfff;
constexpr uint32_t kHostCtrl3Off = 0x8;
constexpr uint32_t kHostCtrl3CmdConflict = 1u << 0;
constexpr uint32_t kEmmcControlOff = 0x2c;
constexpr uint16_t kCardIsEmmc = 1u << 0;
constexpr uint32_t kAtCtrlOff = 0x40;

constexpr uint32_t kDllCtrl = 0x800;
constexpr uint32_t kDllRxclk = 0x804;
constexpr uint32_t kDllTxclk = 0x808;
constexpr uint32_t kDllStrbin = 0x80c;
constexpr uint32_t kDllCmdout = 0x810;
constexpr uint32_t kDllStatus0 = 0x840;
constexpr uint32_t kDllStart = 1u << 0;
constexpr uint32_t kDllReset = 1u << 1;
constexpr uint32_t kDllLocked = 1u << 8;
constexpr uint32_t kDllTimeout = 1u << 9;
constexpr uint32_t kDllStartPointShift = 16;
constexpr uint32_t kDllIncShift = 8;
constexpr uint32_t kDllBypass = 1u << 24;
constexpr uint32_t kDllTapValueSel = 1u << 25;
constexpr uint32_t kDllTapValueShift = 8;
constexpr uint32_t kDllDlyena = 1u << 27;
constexpr uint32_t kDllRxclkSrcsel = 29;
constexpr uint32_t kDllRxclkOriGate = 1u << 31;
constexpr uint32_t kTxclkTapnumFromSw = 1u << 24;
constexpr uint32_t kStrbinTapnumFromSw = 1u << 24;
constexpr uint32_t kStrbinDelayNumSel = 1u << 26;
constexpr uint32_t kStrbinDelayNumShift = 16;
constexpr uint32_t kCmdoutTapnumFromSw = 1u << 24;
constexpr uint32_t kCmdoutSrcClkNeg = 1u << 28;
constexpr uint32_t kCmdoutBothClkEdge = 1u << 30;
constexpr uint32_t kDllRxclkNoInverter = 1;

constexpr uint32_t kRk3588Hs200TxTap = 16;
constexpr uint32_t kRk3588Hs400TxTap = 9;
constexpr uint32_t kRk3588Hs400CmdTap = 8;
constexpr uint32_t kRk3588Hs400StrbinTap = 4;
constexpr uint32_t kRk3588Ddr50StrbinDelayNum = 16;

constexpr uint32_t kIdentHz = 375'000;
constexpr uint32_t kDllBypassMaxHz = 52'000'000;

}  // namespace

zx::result<> RkSdmmc::Start() {
  FDF_LOG(INFO, "rk-sdmmc start");

  zx::result pdev_client =
      incoming()->Connect<fuchsia_hardware_platform_device::Service::Device>();
  if (pdev_client.is_error()) {
    FDF_LOG(ERROR, "connect pdev: %s", pdev_client.status_string());
    return pdev_client.take_error();
  }
  pdev_ = fdf::PDev{std::move(pdev_client.value())};

  if (zx::result result = metadata_server_.SetMetadataFromPDevIfExists(pdev_); result.is_error()) {
    FDF_LOG(ERROR, "sdmmc metadata: %s", result.status_string());
    return result.take_error();
  } else if (!result.value()) {
    if (zx::result set = metadata_server_.SetMetadata(fuchsia_hardware_sdmmc::SdmmcMetadata{{
            .max_frequency = 200'000'000,
            .use_fidl = true,
        }});
        set.is_error()) {
      FDF_LOG(ERROR, "set sdmmc metadata: %s", set.status_string());
      return set.take_error();
    }
  }
  if (zx::result result = metadata_server_.Serve(*outgoing(), dispatcher()); result.is_error()) {
    FDF_LOG(ERROR, "serve sdmmc metadata: %s", result.status_string());
    return result.take_error();
  }
  zx::result have_map = partition_map_metadata_server_.SetMetadataFromPDevIfExists(pdev_);
  if (have_map.is_error()) {
    FDF_LOG(ERROR, "partition map: %s", have_map.status_string());
    return have_map.take_error();
  }
  if (have_map.value()) {
    if (zx::result result = partition_map_metadata_server_.Serve(*outgoing(), dispatcher());
        result.is_error()) {
      FDF_LOG(ERROR, "serve partition map: %s", result.status_string());
      return result.take_error();
    }
  }

  zx::result mmio = pdev_.MapMmio(0);
  if (mmio.is_error()) {
    FDF_LOG(ERROR, "map mmio: %s", mmio.status_string());
    return mmio.take_error();
  }
  mmio_ = *std::move(mmio);

  zx::result irq = pdev_.GetInterrupt(0);
  if (irq.is_ok()) {
    irq_ = std::move(irq.value());
  } else {
    FDF_LOG(WARNING, "no irq: %s", irq.status_string());
  }

  zx::result bti = pdev_.GetBti(0);
  if (bti.is_ok()) {
    bti_ = std::move(bti.value());
  } else {
    FDF_LOG(WARNING, "no bti: %s", bti.status_string());
  }

  zx::result cclk = incoming()->Connect<fuchsia_hardware_clock::Service::Clock>("cclk");
  if (cclk.is_error()) {
    FDF_LOG(ERROR, "connect cclk: %s", cclk.status_string());
    return cclk.take_error();
  }
  cclk_.Bind(std::move(cclk.value()));

  mmio_->Write32(0, VendorArea1() + kHostCtrl3Off);
  mmio_->Write32(0, kDllTxclk);
  mmio_->Write32(0, kDllStrbin);

  fuchsia_hardware_sdhci::Service::InstanceHandler handler(
      {.device = bindings_.CreateHandler(this, fdf::Dispatcher::GetCurrent()->get(),
                                         fidl::kIgnoreBindingClosure)});
  zx::result add = outgoing()->AddService<fuchsia_hardware_sdhci::Service>(std::move(handler));
  if (add.is_error()) {
    FDF_LOG(ERROR, "add sdhci service: %s", add.status_string());
    return add.take_error();
  }

  std::vector<fuchsia_driver_framework::Offer> offers{
      fdf::MakeOffer2<fuchsia_hardware_sdhci::Service>(),
      metadata_server_.MakeOffer(),
  };
  if (auto offer = partition_map_metadata_server_.CreateOffer(); offer.has_value()) {
    offers.push_back(std::move(*offer));
  }
  zx::result child = AddChild("dwcmshc", std::vector<fuchsia_driver_framework::NodeProperty2>{},
                              std::move(offers));
  if (child.is_error()) {
    FDF_LOG(ERROR, "AddChild: %s", child.status_string());
    return child.take_error();
  }
  child_ = std::move(child.value());
  FDF_LOG(INFO, "rk-sdmmc: bound dwcmshc at 0xfe2e0000");
  return zx::ok();
}

void RkSdmmc::GetInterrupt(fdf::Arena& arena, GetInterruptCompleter::Sync& completer) {
  if (!irq_.is_valid()) {
    completer.buffer(arena).ReplyError(ZX_ERR_NOT_FOUND);
    return;
  }
  zx::interrupt irq;
  zx_status_t status = irq_.duplicate(ZX_RIGHT_SAME_RIGHTS, &irq);
  if (status != ZX_OK) {
    completer.buffer(arena).ReplyError(status);
    return;
  }
  completer.buffer(arena).ReplySuccess(std::move(irq));
}

void RkSdmmc::GetSdhciMmio(fdf::Arena& arena, GetSdhciMmioCompleter::Sync& completer) {
  if (!mmio_.has_value()) {
    completer.buffer(arena).ReplyError(ZX_ERR_BAD_STATE);
    return;
  }
  zx::vmo vmo;
  zx_status_t status = mmio_->get_vmo()->duplicate(ZX_RIGHT_SAME_RIGHTS, &vmo);
  if (status != ZX_OK) {
    completer.buffer(arena).ReplyError(status);
    return;
  }
  completer.buffer(arena).ReplySuccess(std::move(vmo), mmio_->get_offset());
}

void RkSdmmc::GetCqhciMmio(fdf::Arena& arena, GetCqhciMmioCompleter::Sync& completer) {
  completer.buffer(arena).ReplyError(ZX_ERR_NOT_SUPPORTED);
}

void RkSdmmc::GetBti(GetBtiRequestView request, fdf::Arena& arena,
                     GetBtiCompleter::Sync& completer) {
  (void)request;
  if (!bti_.is_valid()) {
    completer.buffer(arena).ReplyError(ZX_ERR_NOT_FOUND);
    return;
  }
  zx::bti bti;
  zx_status_t status = bti_.duplicate(ZX_RIGHT_SAME_RIGHTS, &bti);
  if (status != ZX_OK) {
    completer.buffer(arena).ReplyError(status);
    return;
  }
  completer.buffer(arena).ReplySuccess(std::move(bti));
}

void RkSdmmc::GetBaseClock(fdf::Arena& arena, GetBaseClockCompleter::Sync& completer) {
  // CCLK_EMMC after rk-clk assigned-clock-rates (rk3588s.dtsi max-frequency).
  completer.buffer(arena).Reply(200'000'000);
}

void RkSdmmc::GetQuirks(fdf::Arena& arena, GetQuirksCompleter::Sync& completer) {
  completer.buffer(arena).Reply(fuchsia_hardware_sdhci::Quirk::kStripResponseCrcPreserveOrder |
                                    fuchsia_hardware_sdhci::Quirk::kNoHs400EnhancedStrobe |
                                    fuchsia_hardware_sdhci::Quirk::kVendorSetBusFreq |
                                    fuchsia_hardware_sdhci::Quirk::kVendorSetTiming,
                                0);
}

void RkSdmmc::HwReset(fdf::Arena& arena, HwResetCompleter::Sync& completer) {
  completer.buffer(arena).Reply();
}

uint32_t RkSdmmc::VendorArea1() const {
  const uint32_t area = mmio_->Read16(kVendorArea1) & kVendorArea1Mask;
  return area == 0 ? 0x500 : area;
}

zx_status_t RkSdmmc::WaitInternalClockStable() {
  const zx::time deadline = zx::deadline_after(zx::msec(150));
  while (zx::clock::get_monotonic() < deadline) {
    if (mmio_->Read16(kSdhciClockControl) & kInternalClockStable) {
      return ZX_OK;
    }
    zx::nanosleep(zx::deadline_after(zx::usec(1)));
  }
  FDF_LOG(ERROR, "internal clock not stable");
  return ZX_ERR_TIMED_OUT;
}

zx_status_t RkSdmmc::WaitDllLocked(uint32_t* lock_value) {
  const zx::time deadline = zx::deadline_after(zx::msec(500));
  while (zx::clock::get_monotonic() < deadline) {
    const uint32_t status = mmio_->Read32(kDllStatus0);
    if ((status & kDllLocked) && !(status & kDllTimeout)) {
      *lock_value = ((status & 0xff) * 2) & 0xff;
      return ZX_OK;
    }
    zx::nanosleep(zx::deadline_after(zx::usec(1)));
  }
  FDF_LOG(ERROR, "DLL lock timeout");
  return ZX_ERR_TIMED_OUT;
}

zx_status_t RkSdmmc::SetCclk(uint32_t frequency_hz) {
  mmio_->Write16(0, kSdhciClockControl);
  if (frequency_hz == 0) {
    mmio_->Write16(kInternalClockEnable, kSdhciClockControl);
    return WaitInternalClockStable();
  }

  // kedge2 sdhci-of-dwcmshc.c: ident is 375kHz; SDHCI divider is unused.
  uint32_t rate = frequency_hz <= 400'000 ? kIdentHz : frequency_hz;
  const fidl::WireResult set_rate = cclk_->SetRate(rate);
  if (!set_rate.ok()) {
    FDF_LOG(ERROR, "cclk SetRate: %s", set_rate.status_string());
    return set_rate.status();
  }
  if (set_rate->is_error()) {
    FDF_LOG(ERROR, "cclk SetRate %u: %s", rate, zx_status_get_string(set_rate->error_value()));
    return set_rate->error_value();
  }
  FDF_LOG(INFO, "cclk %u", rate);

  uint32_t ctrl3 = mmio_->Read32(VendorArea1() + kHostCtrl3Off);
  ctrl3 &= ~kHostCtrl3CmdConflict;
  mmio_->Write32(ctrl3, VendorArea1() + kHostCtrl3Off);
  mmio_->Write16(0, kSdhciClockControl);

  if (rate <= kDllBypassMaxHz) {
    mmio_->Write32(0, kDllCtrl);
    mmio_->Write32(kDllBypass | kDllStart, kDllCtrl);
    mmio_->Write32(kDllRxclkOriGate, kDllRxclk);
    mmio_->Write32(0, kDllTxclk);
    mmio_->Write32(0, kDllCmdout);
    mmio_->Write32(
        kDllDlyena | kStrbinDelayNumSel | (kRk3588Ddr50StrbinDelayNum << kStrbinDelayNumShift),
        kDllStrbin);
  } else {
    mmio_->Write32(kDllReset, kDllCtrl);
    zx::nanosleep(zx::deadline_after(zx::usec(1)));
    mmio_->Write32(0, kDllCtrl);
    mmio_->Write32((0x5 << kDllStartPointShift) | (0x2 << kDllIncShift) | kDllStart, kDllCtrl);
    uint32_t lock_value = 0;
    if (zx_status_t status = WaitDllLocked(&lock_value); status != ZX_OK) {
      return status;
    }
    const uint32_t tap = kDllTapValueSel | (lock_value << kDllTapValueShift);
    mmio_->Write32((1u << 16) | (3u << 17) | (3u << 19), VendorArea1() + kAtCtrlOff);
    mmio_->Write32(kDllDlyena | kDllRxclkOriGate | tap, kDllRxclk);

    const bool hs400 = timing_ == fuchsia_hardware_sdmmc::wire::SdmmcTiming::kHs400;
    const uint32_t tx_tap = hs400 ? kRk3588Hs400TxTap : kRk3588Hs200TxTap;
    if (hs400) {
      mmio_->Write32(kCmdoutSrcClkNeg | kCmdoutBothClkEdge | kDllDlyena | kRk3588Hs400CmdTap |
                         kCmdoutTapnumFromSw | tap,
                     kDllCmdout);
    }
    mmio_->Write32(kDllDlyena | kTxclkTapnumFromSw | (kDllRxclkNoInverter << kDllRxclkSrcsel) |
                       tx_tap | tap,
                   kDllTxclk);
    mmio_->Write32(kDllDlyena | kRk3588Hs400StrbinTap | kStrbinTapnumFromSw | tap, kDllStrbin);
  }

  mmio_->Write16(kInternalClockEnable, kSdhciClockControl);
  if (zx_status_t status = WaitInternalClockStable(); status != ZX_OK) {
    return status;
  }
  mmio_->Write16(kInternalClockEnable | kSdClockEnable, kSdhciClockControl);
  return ZX_OK;
}

zx_status_t RkSdmmc::SetTiming(fuchsia_hardware_sdmmc::wire::SdmmcTiming timing) {
  uint8_t ctrl1 = mmio_->Read8(kSdhciHostControl1);
  if (timing == fuchsia_hardware_sdmmc::wire::SdmmcTiming::kLegacy) {
    ctrl1 &= static_cast<uint8_t>(~kHighSpeedEnable);
  } else {
    ctrl1 |= static_cast<uint8_t>(kHighSpeedEnable);
  }
  mmio_->Write8(ctrl1, kSdhciHostControl1);

  uint16_t ctrl2 = mmio_->Read16(kSdhciHostControl2) & static_cast<uint16_t>(~kUhsModeMask);
  uint16_t emmc = mmio_->Read16(VendorArea1() + kEmmcControlOff);
  switch (timing) {
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kLegacy:
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kSdr12:
      ctrl2 |= kUhsSdr12;
      break;
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kHs:
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kSdr25:
      ctrl2 |= kUhsSdr25;
      break;
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kHsddr:
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kDdr50:
      ctrl2 |= kUhsDdr50;
      break;
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kHs200:
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kSdr104:
      ctrl2 |= kUhsSdr104;
      break;
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kHs400:
      emmc |= kCardIsEmmc;
      mmio_->Write16(emmc, VendorArea1() + kEmmcControlOff);
      ctrl2 |= kDwcmshcHs400;
      break;
    case fuchsia_hardware_sdmmc::wire::SdmmcTiming::kSdr50:
      ctrl2 |= kUhsSdr50;
      break;
    default:
      return ZX_ERR_INVALID_ARGS;
  }
  mmio_->Write16(ctrl2, kSdhciHostControl2);
  timing_ = timing;
  return ZX_OK;
}

void RkSdmmc::VendorConfigureBus(VendorConfigureBusRequestView request, fdf::Arena& arena,
                                 VendorConfigureBusCompleter::Sync& completer) {
  if (request->is_frequency_hz()) {
    completer.buffer(arena).Reply(zx::make_result(SetCclk(request->frequency_hz())));
    return;
  }
  if (request->is_timing()) {
    completer.buffer(arena).Reply(zx::make_result(SetTiming(request->timing())));
    return;
  }
  completer.buffer(arena).ReplyError(ZX_ERR_STOP);
}

void RkSdmmc::VendorPerformTuning(VendorPerformTuningRequestView request, fdf::Arena& arena,
                                  VendorPerformTuningCompleter::Sync& completer) {
  (void)request;
  completer.buffer(arena).ReplyError(ZX_ERR_STOP);
}

}  // namespace rk_sdmmc

FUCHSIA_DRIVER_EXPORT(rk_sdmmc::RkSdmmc);

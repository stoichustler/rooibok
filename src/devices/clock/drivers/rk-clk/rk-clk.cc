// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "rk-clk.h"

#include <fidl/fuchsia.hardware.platform.device/cpp/fidl.h>
#include <lib/driver/component/cpp/driver_export.h>
#include <lib/driver/component/cpp/node_add_args.h>
#include <lib/driver/platform-device/cpp/pdev.h>
#include <zircon/status.h>

#include <algorithm>

namespace rk_clk {
namespace {

// u-boot-kedge2 arch/arm/include/asm/arch-rockchip/cru_rk3588.h
constexpr uint32_t kClkselCon(uint32_t n) { return 0x300 + n * 4; }
constexpr uint32_t kClkgateCon(uint32_t n) { return 0x800 + n * 4; }

constexpr uint32_t kOscHz = 24'000'000;
constexpr uint32_t kGpllHz = 1'188'000'000;
constexpr uint32_t kCpllHz = 1'500'000'000;

// CRU_CLKSEL_CON77
constexpr uint32_t kCclkEmmcSelShift = 14;
constexpr uint32_t kCclkEmmcSelMask = 3u << kCclkEmmcSelShift;
constexpr uint32_t kCclkEmmcSelGpll = 0;
constexpr uint32_t kCclkEmmcSelCpll = 1;
constexpr uint32_t kCclkEmmcSel24m = 2;
constexpr uint32_t kCclkEmmcDivShift = 8;
constexpr uint32_t kCclkEmmcDivMask = 0x3f << kCclkEmmcDivShift;

// CRU_CLKSEL_CON78
constexpr uint32_t kBclkEmmcSelShift = 5;
constexpr uint32_t kBclkEmmcSelMask = 1u << kBclkEmmcSelShift;
constexpr uint32_t kBclkEmmcSelGpll = 0;
constexpr uint32_t kBclkEmmcSelCpll = 1;
constexpr uint32_t kBclkEmmcDivShift = 0;
constexpr uint32_t kBclkEmmcDivMask = 0x1f << kBclkEmmcDivShift;

// Linux clk-rk3588.c GATE(...) on RK3588_CLKGATE_CON(31), CLK_GATE_SET_TO_DISABLE.
constexpr uint32_t kEmmcGateCon = 31;
constexpr uint32_t kHclkNvmRootBit = 0;
constexpr uint32_t kAclkNvmRootBit = 1;
constexpr uint32_t kHclkNvmBit = 2;
constexpr uint32_t kHclkEmmcBit = 4;
constexpr uint32_t kAclkEmmcBit = 5;
constexpr uint32_t kCclkEmmcBit = 6;
constexpr uint32_t kBclkEmmcBit = 7;
constexpr uint32_t kTmclkEmmcBit = 8;

uint32_t DivRoundUp(uint32_t n, uint32_t d) { return (n + d - 1) / d; }

uint32_t DivToRate(uint32_t input_rate, uint32_t div) { return input_rate / (div + 1); }

}  // namespace

void RkClk::HiwordWrite(uint32_t offset, uint32_t clr, uint32_t set) {
  cru_->Write32(((clr | set) << 16) | set, offset);
}

zx_status_t RkClk::Gate(uint32_t bit, bool enable) {
  const uint32_t mask = 1u << bit;
  // CLK_GATE_SET_TO_DISABLE: clear bit to enable.
  HiwordWrite(kClkgateCon(kEmmcGateCon), mask, enable ? 0 : mask);
  return ZX_OK;
}

zx_status_t RkClk::EnableClk(uint32_t id) {
  switch (id) {
    case kHclkEmmc:
      Gate(kHclkNvmRootBit, true);
      Gate(kAclkNvmRootBit, true);
      Gate(kHclkNvmBit, true);
      return Gate(kHclkEmmcBit, true);
    case kAclkEmmc:
      Gate(kAclkNvmRootBit, true);
      return Gate(kAclkEmmcBit, true);
    case kCclkEmmc:
      return Gate(kCclkEmmcBit, true);
    case kBclkEmmc:
      return Gate(kBclkEmmcBit, true);
    case kTmclkEmmc:
      return Gate(kTmclkEmmcBit, true);
    default:
      return ZX_ERR_NOT_SUPPORTED;
  }
}

zx_status_t RkClk::DisableClk(uint32_t id) {
  switch (id) {
    case kHclkEmmc:
      return Gate(kHclkEmmcBit, false);
    case kAclkEmmc:
      return Gate(kAclkEmmcBit, false);
    case kCclkEmmc:
      return Gate(kCclkEmmcBit, false);
    case kBclkEmmc:
      return Gate(kBclkEmmcBit, false);
    case kTmclkEmmc:
      return Gate(kTmclkEmmcBit, false);
    default:
      return ZX_ERR_NOT_SUPPORTED;
  }
}

zx_status_t RkClk::SetRateHz(uint32_t id, uint64_t hz) {
  if (hz == 0 || hz > UINT32_MAX) {
    return ZX_ERR_INVALID_ARGS;
  }
  const uint32_t rate = static_cast<uint32_t>(hz);

  if (id == kTmclkEmmc) {
    return rate == kOscHz ? ZX_OK : ZX_ERR_NOT_SUPPORTED;
  }

  uint32_t sel;
  uint32_t div;
  uint32_t sel_mask;
  uint32_t sel_shift;
  uint32_t div_mask;
  uint32_t div_shift;
  uint32_t con;

  if (id == kCclkEmmc) {
    con = 77;
    sel_mask = kCclkEmmcSelMask;
    sel_shift = kCclkEmmcSelShift;
    div_mask = kCclkEmmcDivMask;
    div_shift = kCclkEmmcDivShift;
    if (kOscHz % rate == 0) {
      sel = kCclkEmmcSel24m;
      div = DivRoundUp(kOscHz, rate);
    } else if (kCpllHz % rate == 0) {
      sel = kCclkEmmcSelCpll;
      div = DivRoundUp(kCpllHz, rate);
    } else {
      sel = kCclkEmmcSelGpll;
      div = DivRoundUp(kGpllHz, rate);
    }
  } else if (id == kBclkEmmc) {
    con = 78;
    sel_mask = kBclkEmmcSelMask;
    sel_shift = kBclkEmmcSelShift;
    div_mask = kBclkEmmcDivMask;
    div_shift = kBclkEmmcDivShift;
    if (kCpllHz % rate == 0) {
      sel = kBclkEmmcSelCpll;
      div = DivRoundUp(kCpllHz, rate);
    } else {
      sel = kBclkEmmcSelGpll;
      div = DivRoundUp(kGpllHz, rate);
    }
  } else {
    return ZX_ERR_NOT_SUPPORTED;
  }

  const uint32_t div_max = (div_mask >> div_shift) + 1;
  if (div == 0 || div > div_max) {
    return ZX_ERR_INVALID_ARGS;
  }
  HiwordWrite(kClkselCon(con), sel_mask | div_mask, (sel << sel_shift) | ((div - 1) << div_shift));
  return ZX_OK;
}

zx::result<uint64_t> RkClk::GetRateHz(uint32_t id) {
  if (id == kTmclkEmmc) {
    return zx::ok(kOscHz);
  }

  uint32_t con;
  uint32_t sel;
  uint32_t div;
  if (id == kCclkEmmc) {
    con = cru_->Read32(kClkselCon(77));
    div = (con & kCclkEmmcDivMask) >> kCclkEmmcDivShift;
    sel = (con & kCclkEmmcSelMask) >> kCclkEmmcSelShift;
    uint32_t prate = kOscHz;
    if (sel == kCclkEmmcSelGpll) {
      prate = kGpllHz;
    } else if (sel == kCclkEmmcSelCpll) {
      prate = kCpllHz;
    }
    return zx::ok(DivToRate(prate, div));
  }
  if (id == kBclkEmmc) {
    con = cru_->Read32(kClkselCon(78));
    div = (con & kBclkEmmcDivMask) >> kBclkEmmcDivShift;
    sel = (con & kBclkEmmcSelMask) >> kBclkEmmcSelShift;
    const uint32_t prate = (sel == kBclkEmmcSelCpll) ? kCpllHz : kGpllHz;
    return zx::ok(DivToRate(prate, div));
  }
  return zx::error(ZX_ERR_NOT_SUPPORTED);
}

zx_status_t RkClk::ApplyEmmcAssignedClocks() {
  // rk3588s.dtsi sdhci@fe2e0000 assigned-clocks / assigned-clock-rates.
  zx_status_t status = EnableClk(kHclkEmmc);
  if (status != ZX_OK) {
    return status;
  }
  status = EnableClk(kAclkEmmc);
  if (status != ZX_OK) {
    return status;
  }
  status = EnableClk(kCclkEmmc);
  if (status != ZX_OK) {
    return status;
  }
  status = EnableClk(kBclkEmmc);
  if (status != ZX_OK) {
    return status;
  }
  status = EnableClk(kTmclkEmmc);
  if (status != ZX_OK) {
    return status;
  }
  status = SetRateHz(kBclkEmmc, 200'000'000);
  if (status != ZX_OK) {
    return status;
  }
  return SetRateHz(kTmclkEmmc, 24'000'000);
}

zx::result<> RkClk::Start() {
  zx::result pdev_client =
      incoming()->Connect<fuchsia_hardware_platform_device::Service::Device>();
  if (pdev_client.is_error()) {
    FDF_LOG(ERROR, "connect pdev: %s", pdev_client.status_string());
    return pdev_client.take_error();
  }
  fdf::PDev pdev{std::move(pdev_client.value())};

  if (zx::result result = clock_ids_metadata_server_.SetMetadataFromPDevIfExists(pdev);
      result.is_error()) {
    FDF_LOG(ERROR, "clock ids metadata: %s", result.status_string());
    return result.take_error();
  }
  if (zx::result result = clock_ids_metadata_server_.Serve(*outgoing(), dispatcher());
      result.is_error()) {
    FDF_LOG(ERROR, "serve clock ids: %s", result.status_string());
    return result.take_error();
  }
  if (zx::result result = clock_init_metadata_server_.SetMetadataFromPDevIfExists(pdev);
      result.is_error()) {
    FDF_LOG(ERROR, "clock init metadata: %s", result.status_string());
    return result.take_error();
  }
  if (zx::result result = clock_init_metadata_server_.Serve(*outgoing(), dispatcher());
      result.is_error()) {
    FDF_LOG(ERROR, "serve clock init: %s", result.status_string());
    return result.take_error();
  }

  zx::result mmio = pdev.MapMmio(0);
  if (mmio.is_error()) {
    FDF_LOG(ERROR, "map cru: %s", mmio.status_string());
    return mmio.take_error();
  }
  cru_ = *std::move(mmio);

  if (zx_status_t status = ApplyEmmcAssignedClocks(); status != ZX_OK) {
    FDF_LOG(ERROR, "emmc clocks: %s", zx_status_get_string(status));
    return zx::error(status);
  }

  fuchsia_hardware_clockimpl::Service::InstanceHandler handler(
      {.device = bindings_.CreateHandler(this, fdf::Dispatcher::GetCurrent()->get(),
                                         fidl::kIgnoreBindingClosure)});
  zx::result add = outgoing()->AddService<fuchsia_hardware_clockimpl::Service>(std::move(handler));
  if (add.is_error()) {
    FDF_LOG(ERROR, "add clockimpl: %s", add.status_string());
    return add.take_error();
  }

  std::vector offers = {
      fdf::MakeOffer2<fuchsia_hardware_clockimpl::Service>(),
      clock_ids_metadata_server_.MakeOffer(),
      clock_init_metadata_server_.MakeOffer(),
  };
  zx::result child = AddChild("clocks", std::vector<fuchsia_driver_framework::NodeProperty2>{},
                              std::move(offers));
  if (child.is_error()) {
    FDF_LOG(ERROR, "AddChild: %s", child.status_string());
    return child.take_error();
  }
  child_ = std::move(child.value());
  FDF_LOG(INFO, "rk-clk: cru 0xfd7c0000, eMMC clocks enabled");
  return zx::ok();
}

void RkClk::Enable(fuchsia_hardware_clockimpl::wire::ClockImplEnableRequest* request,
                   fdf::Arena& arena, EnableCompleter::Sync& completer) {
  completer.buffer(arena).Reply(zx::make_result(EnableClk(request->id)));
}

void RkClk::Disable(fuchsia_hardware_clockimpl::wire::ClockImplDisableRequest* request,
                    fdf::Arena& arena, DisableCompleter::Sync& completer) {
  completer.buffer(arena).Reply(zx::make_result(DisableClk(request->id)));
}

void RkClk::IsEnabled(fuchsia_hardware_clockimpl::wire::ClockImplIsEnabledRequest* request,
                      fdf::Arena& arena, IsEnabledCompleter::Sync& completer) {
  (void)request;
  completer.buffer(arena).ReplyError(ZX_ERR_NOT_SUPPORTED);
}

void RkClk::SetRate(fuchsia_hardware_clockimpl::wire::ClockImplSetRateRequest* request,
                    fdf::Arena& arena, SetRateCompleter::Sync& completer) {
  completer.buffer(arena).Reply(zx::make_result(SetRateHz(request->id, request->hz)));
}

void RkClk::QuerySupportedRate(
    fuchsia_hardware_clockimpl::wire::ClockImplQuerySupportedRateRequest* request,
    fdf::Arena& arena, QuerySupportedRateCompleter::Sync& completer) {
  auto rate = GetRateHz(request->id);
  if (rate.is_error()) {
    completer.buffer(arena).ReplyError(rate.error_value());
    return;
  }
  completer.buffer(arena).ReplySuccess(std::min(request->hz, rate.value()));
}

void RkClk::GetRate(fuchsia_hardware_clockimpl::wire::ClockImplGetRateRequest* request,
                    fdf::Arena& arena, GetRateCompleter::Sync& completer) {
  auto rate = GetRateHz(request->id);
  if (rate.is_error()) {
    completer.buffer(arena).ReplyError(rate.error_value());
    return;
  }
  completer.buffer(arena).ReplySuccess(rate.value());
}

void RkClk::SetInput(fuchsia_hardware_clockimpl::wire::ClockImplSetInputRequest* request,
                     fdf::Arena& arena, SetInputCompleter::Sync& completer) {
  (void)request;
  completer.buffer(arena).ReplyError(ZX_ERR_NOT_SUPPORTED);
}

void RkClk::GetNumInputs(fuchsia_hardware_clockimpl::wire::ClockImplGetNumInputsRequest* request,
                         fdf::Arena& arena, GetNumInputsCompleter::Sync& completer) {
  (void)request;
  completer.buffer(arena).ReplyError(ZX_ERR_NOT_SUPPORTED);
}

void RkClk::GetInput(fuchsia_hardware_clockimpl::wire::ClockImplGetInputRequest* request,
                     fdf::Arena& arena, GetInputCompleter::Sync& completer) {
  (void)request;
  completer.buffer(arena).ReplyError(ZX_ERR_NOT_SUPPORTED);
}

void RkClk::GetClockProperties(fdf::Arena& arena, GetClockPropertiesCompleter::Sync& completer) {
  fidl::VectorView<fuchsia_hardware_clockimpl::wire::ClockProperties> props(arena, 5);
  const struct {
    uint32_t id;
    const char* name;
  } kClocks[] = {
      {kHclkEmmc, "hclk_emmc"}, {kAclkEmmc, "aclk_emmc"},   {kCclkEmmc, "cclk_emmc"},
      {kBclkEmmc, "bclk_emmc"}, {kTmclkEmmc, "tmclk_emmc"},
  };
  for (size_t i = 0; i < std::size(kClocks); i++) {
    props[i] = fuchsia_hardware_clockimpl::wire::ClockProperties::Builder(arena)
                   .clock_id(kClocks[i].id)
                   .clock_name(fidl::StringView::FromExternal(kClocks[i].name))
                   .Build();
  }
  completer.buffer(arena).ReplySuccess(props);
}

}  // namespace rk_clk

FUCHSIA_DRIVER_EXPORT(rk_clk::RkClk);

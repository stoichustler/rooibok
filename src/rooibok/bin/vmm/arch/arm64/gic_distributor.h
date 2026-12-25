// Copyright 2017 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_VIRTUALIZATION_BIN_VMM_ARCH_ARM64_GIC_DISTRIBUTOR_H_
#define SRC_VIRTUALIZATION_BIN_VMM_ARCH_ARM64_GIC_DISTRIBUTOR_H_

#include <fuchsia/sysinfo/cpp/fidl.h>
#include <lib/stdcompat/span.h>
#include <lib/zx/interrupt.h>
#include <limits.h>

#include <map>
#include <mutex>
#include <vector>

#include "src/rooibok/bin/vmm/io.h"
#include "src/rooibok/bin/vmm/platform_device.h"

class Guest;
class Vcpu;

// Implements GIC redistributor.
class GicRedistributor : public IoHandler {
 public:
  GicRedistributor(uint16_t id, bool last) : id_(id), last_(last) {}

  zx_status_t Read(uint64_t addr, IoValue* value) override;
  zx_status_t Write(uint64_t addr, const IoValue& value) override;
  std::string_view Name() const override { return "GIC Redistributor"; }

  bool IsEnabled(uint32_t vector) const;

 private:
  uint16_t id_;
  bool last_;

  // Tracks whether SGIs and PPIs are enabled.
  uint32_t enabled_;

  // Tracks whether SGIs and PPIs are activated.
  uint32_t is_active_;
};

// Implements GIC distributor.
class GicDistributor : public IoHandler, public PlatformDevice {
 public:
  GicDistributor(Guest* guest);

  // `gicd_paddr` / `gicr_paddr` 0 = Fuchsia virt defaults. Non-zero overlays
  // those guest PAs (Rooibok uses the SoC GIC window).
  zx_status_t Init(uint8_t num_cpus, uint64_t gicd_paddr = 0, uint64_t gicr_paddr = 0)
      __TA_NO_THREAD_SAFETY_ANALYSIS;

  zx_status_t Interrupt(uint32_t vector);

#ifdef __ROOIBOK__
  // mt8668: bind host SPIs (GIC INTIDs) as ZX_INTERRUPT_PASSTHROUGH.
  zx_status_t PassThroughInterrupts(const std::vector<uint32_t>& vectors);
  zx_status_t RegisterVcpu(uint8_t vcpu_num, class Vcpu* vcpu);
#endif

  // |IoHandler|
  zx_status_t Read(uint64_t addr, IoValue* value) override;
  zx_status_t Write(uint64_t addr, const IoValue& value) override;
  std::string_view Name() const override { return "GIC Distributor"; }

  // |PlatformDevice|
  zx_status_t ConfigureZbi(cpp20::span<std::byte> zbi) const override;
  zx_status_t ConfigureDtb(void* dtb) const override;

 private:
  // NOTE: This must match the same constant in arch/hypervisor.h within Zircon.
#ifdef __ROOIBOK__
  static constexpr size_t kNumInterrupts = 1024;
#else
  static constexpr size_t kNumInterrupts = 256;
#endif
  static constexpr uint8_t kSpiBase = 32;

  Guest* guest_;
  uint64_t gicd_paddr_ = 0;
  uint64_t gicr_paddr_ = 0;
  fuchsia::sysinfo::InterruptControllerType type_ =
      fuchsia::sysinfo::InterruptControllerType::GIC_V2;

  std::map<uint32_t, zx::interrupt> interrupts_;

  mutable std::mutex mutex_;
  bool affinity_routing_ __TA_GUARDED(mutex_) = false;
  std::vector<GicRedistributor> __TA_GUARDED(mutex_) redistributors_;

  // Tracks whether SPIs are enabled.
  uint8_t enabled_[(kNumInterrupts - kSpiBase) / CHAR_BIT] __TA_GUARDED(mutex_) = {};

  // SPI routing uses these CPU masks.
  uint8_t cpu_masks_[kNumInterrupts - kSpiBase] __TA_GUARDED(mutex_) = {};

  // Configuration registers. We skip ICFGR0 (for SGIs) as it is RAO/WI.
  uint32_t cfg_[31] __TA_GUARDED(mutex_) = {};

  // Tracks whether SPIs are activated.
  uint32_t is_active_[31] __TA_GUARDED(mutex_) = {};

  zx_status_t TargetInterrupt(uint32_t vector, uint8_t cpu_mask);
  zx_status_t BindVcpus(uint32_t vector, uint8_t cpu_mask);
#ifdef __ROOIBOK__
  zx_status_t MaskInterrupt(uint32_t vector) __TA_REQUIRES(mutex_);
  zx_status_t UnmaskInterrupt(uint32_t vector) __TA_REQUIRES(mutex_);
  class Vcpu* vcpus_[8] = {};
#endif
};

#endif  // SRC_VIRTUALIZATION_BIN_VMM_ARCH_ARM64_GIC_DISTRIBUTOR_H_

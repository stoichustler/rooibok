// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/vmm/vcpu.h"

#include <fuchsia/scheduler/deprecated/cpp/fidl.h>
#include <lib/fdio/directory.h>
#include <lib/syslog/cpp/macros.h>
#include <lib/zx/interrupt.h>
#include <lib/zx/profile.h>
#include <lib/zx/thread.h>
#include <lib/zx/vmo.h>
#include <zircon/syscalls.h>

#include <mutex>
#include <thread>
#include <vector>

#include "src/virtualization/bin/vmm/guest.h"
#include "src/virtualization/bin/vmm/sysinfo.h"

#if __aarch64__
#include "src/virtualization/bin/vmm/arch/arm64/gic_distributor.h"
#endif

namespace rooibok {
namespace {

std::mutex g_bind_lock;
std::vector<uint32_t> g_pcpu;

struct MappedVmem {
  zx::vmo vmo;
};

std::mutex g_map_lock;
std::vector<MappedVmem> g_mapped;

#if __aarch64__
void VmemIrqLoop(zx::interrupt interrupt, GicDistributor* gic, uint32_t vector) {
  for (;;) {
    zx_status_t status = interrupt.wait(nullptr);
    if (status == ZX_ERR_CANCELED) {
      return;
    }
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Vmem irq " << vector << " wait";
      return;
    }
    status = gic->Interrupt(vector);
    if (status != ZX_OK) {
      FX_PLOGS(WARNING, status) << "Vmem irq " << vector << " inject";
    }
  }
}
#endif

}  // namespace

void SetCpuBind(std::vector<uint32_t> pcpu) {
  std::lock_guard<std::mutex> lock(g_bind_lock);
  g_pcpu = std::move(pcpu);
}

zx_status_t BindCurrentThread(uint64_t vcpu_id) {
  uint32_t pcpu = 0;
  {
    std::lock_guard<std::mutex> lock(g_bind_lock);
    if (g_pcpu.empty()) {
      return ZX_OK;
    }
    if (vcpu_id >= g_pcpu.size()) {
      return ZX_ERR_OUT_OF_RANGE;
    }
    pcpu = g_pcpu[vcpu_id];
  }

  fuchsia::scheduler::deprecated::ProfileProviderSyncPtr provider;
  zx_status_t status = fdio_service_connect_by_name(
      fuchsia::scheduler::deprecated::ProfileProvider::Name_,
      provider.NewRequest().TakeChannel().release());
  if (status != ZX_OK) {
    FX_PLOGS(WARNING, status) << "connect ProfileProvider";
    return status;
  }

  fuchsia::scheduler::deprecated::CpuSet cpu_set = {};
  cpu_set.mask[0] = 1ull << pcpu;
  zx_status_t fidl_status = ZX_OK;
  zx::profile profile;
  status = provider->GetCpuAffinityProfile(cpu_set, &fidl_status, &profile);
  if (status != ZX_OK) {
    FX_PLOGS(WARNING, status) << "GetCpuAffinityProfile";
    return status;
  }
  if (fidl_status != ZX_OK) {
    FX_PLOGS(WARNING, fidl_status) << "GetCpuAffinityProfile";
    return fidl_status;
  }

  status = zx::thread::self()->set_profile(profile, 0);
  if (status != ZX_OK) {
    FX_PLOGS(WARNING, status) << "set_profile pcpu=" << pcpu;
    return status;
  }

  FX_LOGS(INFO) << "vcpu-" << vcpu_id << " bound to pcpu " << pcpu;
  return ZX_OK;
}

zx_status_t MapVmem(Guest* guest, const std::vector<GuestVmem>& vmem) {
  if (vmem.empty()) {
    return ZX_OK;
  }

  zx::resource mmio_resource;
  zx_status_t status = get_mmio_resource(&mmio_resource);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to get MMIO resource";
    return status;
  }

  for (const auto& window : vmem) {
    MappedVmem mapped;
    status = zx::vmo::create_physical(mmio_resource, window.base, window.size, &mapped.vmo);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Vmem " << window.name << " create_physical 0x" << std::hex
                              << window.base;
      return status;
    }
    status = mapped.vmo.set_cache_policy(ZX_CACHE_POLICY_UNCACHED_DEVICE);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Vmem " << window.name << " UNCACHED_DEVICE";
      return status;
    }
    zx_gpaddr_t addr = 0;
    status = guest->vmar().map(ZX_VM_PERM_READ | ZX_VM_PERM_WRITE | ZX_VM_SPECIFIC |
                                   ZX_VM_REQUIRE_NON_RESIZABLE,
                               window.base, mapped.vmo, 0, window.size, &addr);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Vmem " << window.name << " map 0x" << std::hex << window.base;
      return status;
    }
    FX_LOGS(INFO) << "Vmem " << window.name << " 0x" << std::hex << window.base << "+0x"
                  << window.size;
    std::lock_guard<std::mutex> lock(g_map_lock);
    g_mapped.push_back(std::move(mapped));
  }
  return ZX_OK;
}

#if __aarch64__
zx_status_t BindVmemIrqs(GicDistributor* gic, const std::vector<GuestVmem>& vmem) {
  if (vmem.empty()) {
    return ZX_OK;
  }
  zx::resource irq_resource;
  zx_status_t status = get_irq_resource(&irq_resource);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to get IRQ resource";
    return status;
  }

  for (const auto& window : vmem) {
    for (uint32_t vector : window.irqs) {
      zx::interrupt interrupt;
      status = zx::interrupt::create(irq_resource, vector, 0, &interrupt);
      if (status != ZX_OK) {
        FX_PLOGS(ERROR, status) << "Vmem " << window.name << " irq " << vector;
        return status;
      }
      std::thread(VmemIrqLoop, std::move(interrupt), gic, vector).detach();
      FX_LOGS(INFO) << "Vmem " << window.name << " irq " << vector;
    }
  }
  return ZX_OK;
}
#endif

}  // namespace rooibok

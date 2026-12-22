// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_VMM_VCPU_H_
#define SRC_ROOIBOK_VMM_VCPU_H_

#include <zircon/types.h>

#include <vector>

#include "src/rooibok/bin/rbk/vmid.h"

class Guest;
#if __aarch64__
class GicDistributor;
#endif

namespace rooibok {

// Process-local pCPU table from DTB `pcpu`. Empty when `sched-policy` is 0.
void SetCpuBind(std::vector<uint32_t> pcpu);

// Pin this vCPU thread to `pcpu[vcpu_id]`. No-op if SetCpuBind was not called.
zx_status_t BindCurrentThread(uint64_t vcpu_id);

// Identity-map DTB `vmem` windows into the guest VMAR (UNCACHED_DEVICE, no exec).
zx_status_t MapVmem(Guest* guest, const std::vector<GuestVmem>& vmem);

#if __aarch64__
// Bind host SPIs listed on `vmem` children and inject them into the virt GIC.
zx_status_t BindVmemIrqs(GicDistributor* gic, const std::vector<GuestVmem>& vmem);
#endif

}  // namespace rooibok

#endif  // SRC_ROOIBOK_VMM_VCPU_H_

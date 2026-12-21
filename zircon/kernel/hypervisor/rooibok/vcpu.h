// Copyright 2026 The Fuchsia Authors
//
// Use of this source code is governed by a MIT-style
// license that can be found in the LICENSE file or at
// https://opensource.org/licenses/MIT

#ifndef ZIRCON_KERNEL_HYPERVISOR_ROOIBOK_VCPU_H_
#define ZIRCON_KERNEL_HYPERVISOR_ROOIBOK_VCPU_H_

#include <kernel/cpu.h>

namespace rooibok {

// Pin only. Period / budget / hint live in sched.cc.
//
//   userspace BindCurrentThread   soft 1<<pcpu[N]   (ProfileProvider)
//   zx_vcpu_create
//     PinCurrentCpu               promote to hard, return that pCPU
//     VcpuGroup[pcpu].Add         arm period timer
//   Enter
//     CheckPinned                 fail if not on that bit
//
// Pin to the bind mask, not arch_curr_cpu_num(): the thread may not have
// migrated yet. CPU_MASK_ALL -> INVALID_CPU (stock Enter, no group).

cpu_num_t PinCurrentCpu();
bool CheckPinned();

}  // namespace rooibok

#endif  // ZIRCON_KERNEL_HYPERVISOR_ROOIBOK_VCPU_H_

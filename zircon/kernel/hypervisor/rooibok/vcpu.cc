// Copyright 2026 The Fuchsia Authors
//
// Use of this source code is governed by a MIT-style
// license that can be found in the LICENSE file or at
// https://opensource.org/licenses/MIT

#include "vcpu.h"

#include <arch/ops.h>
#include <kernel/thread.h>
#include <ktl/bit.h>

#include <ktl/enforce.h>

// Soft affinity from ProfileProvider is one bit. Promote it to hard so
// YieldOnHostIrq and CheckPinned see a single-CPU mask. Hard already one
// bit: keep it. Anything else: leave affinity, no group.

namespace rooibok {

cpu_num_t PinCurrentCpu() {
  Thread* thread = Thread::Current::Get();
  const cpu_mask_t hard = thread->GetCpuAffinity();
  const cpu_mask_t soft = thread->GetSoftCpuAffinity();

  cpu_mask_t pin = 0;
  if (ktl::popcount(soft) == 1) {
    pin = soft;
  } else if (ktl::popcount(hard) == 1) {
    pin = hard;
  } else {
    return INVALID_CPU;
  }

  thread->SetCpuAffinity(pin);
  return lowest_cpu_set(pin);
}

// Enter invariant: hard mask is one bit and we are on it.
bool CheckPinned() {
  Thread* thread = Thread::Current::Get();
  const cpu_mask_t hard = thread->GetCpuAffinity();
  if (ktl::popcount(hard) != 1) {
    return false;
  }
  return (hard & cpu_num_to_mask(arch_curr_cpu_num())) != 0;
}

}  // namespace rooibok

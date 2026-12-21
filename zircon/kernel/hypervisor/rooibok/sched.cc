// Copyright 2026 The Fuchsia Authors
//
// Use of this source code is governed by a MIT-style
// license that can be found in the LICENSE file or at
// https://opensource.org/licenses/MIT

#include "sched.h"

#include <arch/hypervisor.h>
#include <lib/kconcurrent/chainlock_transaction.h>
#include <platform.h>

#include <kernel/thread.h>
#include <ktl/algorithm.h>
#include <ktl/bit.h>

#include <ktl/enforce.h>

// Resume is the only scheduling point. Policy never owns the run queue.
//
//   zx_vcpu_enter
//     CheckPinned                         (vcpu.cc)
//     do
//       OnResumePre
//         exclusive  -> Reschedule        host leftover this period
//         shared     -> AddSchedHint      IRQ / overload (idle on kedge2)
//       timer_maybe_interrupt / gich
//       el2_enter                         guest CNTV; host CNTP
//       host IRQ or period timer
//         MarkNeedSched
//         YieldOnHostIrq -> Reschedule    EL2 ate the tick
//     while ZX_OK
//
// PeriodTick is IRQ context: refill + MarkNeedSched only. Do not Reschedule
// here. Next OnResumePre (thread context) is the leftover.
//
// Host timer is CNTP. Guest owns CNTV. EL2 does not share one compare.
//
// Later (do not put in scheduler.cc):
//   2  shared-core hint when DTB pcpu overlaps
//   3  occupancy shm RUN/PAUSE/SHARE
//   4  guest peek (preempt_count / FIFO) and PELT

namespace rooibok {

VcpuGroup VcpuGroup::groups_[kMaxVcpuCount];
Vcpu* VcpuGroup::table_[kMaxVmCount][kMaxVcpuCount] = {};

// Fair BaseProfile. Occupancy / peek later feed this same call.
void ApplyHint(Thread* thread, int priority) {
  if (thread == nullptr) {
    return;
  }
  priority = ktl::clamp(priority, LOWEST_PRIORITY + 1, HIGHEST_PRIORITY);
  thread->SetBaseProfile(SchedulerState::BaseProfile{priority});
}

void Reschedule() { Thread::Current::Reschedule(); }

void Yield() { Thread::Current::Yield(); }

zx_duration_mono_t RuntimeNs(Thread* thread) {
  SingleChainLockGuard guard{IrqSaveOption, thread->get_lock(), CLT_TAG("rooibok::RuntimeNs")};
  return thread->scheduler_state().runtime_ns();
}

thread_state State(Thread* thread) {
  SingleChainLockGuard guard{IrqSaveOption, thread->get_lock(), CLT_TAG("rooibok::State")};
  return thread->state();
}

// Always Reschedule. Skipping on SPSR.I starved host UART while Linux
// booted with IRQs masked. guest_irqs_masked kept for a later skip policy.
void YieldOnHostIrq(bool guest_irqs_masked) {
  (void)guest_irqs_masked;
  Thread* thread = Thread::Current::Get();
  if (ktl::popcount(thread->GetCpuAffinity()) != 1) {
    return;
  }
  Thread::Current::Reschedule();
}

VcpuGroup* VcpuGroup::Get(uint32_t pcpu) {
  if (pcpu >= kMaxVcpuCount) {
    return nullptr;
  }
  return &groups_[pcpu];
}

Vcpu* VcpuGroup::GetVcpu(uint8_t vmid, uint8_t vcpuid) {
  Guard<SpinLock, IrqSave> guard{&table_lock_};
  if (vmid >= kMaxVmCount || vcpuid >= kMaxVcpuCount) {
    return nullptr;
  }
  return table_[vmid][vcpuid];
}

void VcpuGroup::SetOnline(bool online) {
  if (online) {
    online_count_.fetch_add(1, ktl::memory_order_relaxed);
  } else {
    uint32_t prev = online_count_.load(ktl::memory_order_relaxed);
    while (prev > 0 &&
           !online_count_.compare_exchange_weak(prev, prev - 1, ktl::memory_order_relaxed)) {
    }
  }
}

// Host Timer on CNTP. Fires in EL2 as a physical IRQ (HCR.IMO).
void VcpuGroup::ArmPeriodTimer() {
  if (period_armed_.exchange(true, ktl::memory_order_relaxed)) {
    return;
  }
  period_timer_.SetOneshot(current_mono_time() + sched_period_, PeriodTick, this);
}

void VcpuGroup::DisarmPeriodTimer() {
  if (!period_armed_.exchange(false, ktl::memory_order_relaxed)) {
    return;
  }
  period_timer_.Cancel();
}

// Zero PeriodRuntime for every VCPU on this pCPU. Does not restore priority.
void VcpuGroup::RefillPeriod() {
  Vcpu* snapshot[kMaxVcpuCount] = {};
  size_t n = 0;
  {
    Guard<SpinLock, IrqSave> guard{&lock_};
    for (Vcpu& vcpu : vcpus_) {
      if (n >= kMaxVcpuCount) {
        break;
      }
      snapshot[n++] = &vcpu;
    }
  }
  for (size_t i = 0; i < n; ++i) {
    snapshot[i]->ResetPeriodRuntime();
  }
}

// Timer callback: IRQ context. Re-arm; leftover happens on next Resume.
void VcpuGroup::PeriodTick(Timer* timer, zx_time_t now, void* arg) {
  (void)timer;
  (void)now;
  auto* group = static_cast<VcpuGroup*>(arg);
  group->period_armed_.store(false, ktl::memory_order_relaxed);
  group->RefillPeriod();
  group->MarkNeedSched();
  if (group->OnlineCount() > 0) {
    group->ArmPeriodTimer();
  }
}

void VcpuGroup::Add(Vcpu* vcpu) {
  DEBUG_ASSERT(vcpu != nullptr);
  {
    Guard<SpinLock, IrqSave> guard{&lock_};
    vcpus_.push_back(vcpu);
  }
  {
    Guard<SpinLock, IrqSave> guard{&table_lock_};
    const uint8_t vmid = vcpu->guest().vmid();
    const uint8_t vcpuid = vcpu->id();
    if (vmid < kMaxVmCount && vcpuid < kMaxVcpuCount) {
      table_[vmid][vcpuid] = vcpu;
    }
  }
  SetOnline(true);
  ArmPeriodTimer();
}

void VcpuGroup::Remove(Vcpu* vcpu) {
  DEBUG_ASSERT(vcpu != nullptr);
  {
    Guard<SpinLock, IrqSave> guard{&lock_};
    if (vcpu->InContainer()) {
      vcpus_.erase(*vcpu);
    }
  }
  {
    Guard<SpinLock, IrqSave> guard{&table_lock_};
    const uint8_t vmid = vcpu->guest().vmid();
    const uint8_t vcpuid = vcpu->id();
    if (vmid < kMaxVmCount && vcpuid < kMaxVcpuCount && table_[vmid][vcpuid] == vcpu) {
      table_[vmid][vcpuid] = nullptr;
    }
  }
  SetOnline(false);
  if (OnlineCount() == 0) {
    DisarmPeriodTimer();
  }
}

void VcpuGroup::MarkNeedSched() { need_sched_.store(true, ktl::memory_order_relaxed); }

// Before eret. Snapshot under lock_, then drop it before Reschedule /
// SetBaseProfile (RescheduleCommon requires zero spinlocks).
void VcpuGroup::OnResumePre() {
  if (!need_sched_.exchange(false, ktl::memory_order_relaxed)) {
    return;
  }

  Vcpu* snapshot[kMaxVcpuCount] = {};
  size_t n = 0;
  {
    Guard<SpinLock, IrqSave> guard{&lock_};
    for (Vcpu& vcpu : vcpus_) {
      if (n >= kMaxVcpuCount) {
        break;
      }
      snapshot[n++] = &vcpu;
    }
  }

  // Exclusive pCPU: period timer is the host leftover. Do not change Fair
  // priority. Reschedule so debuglog/console can run this period.
  if (OnlineCount() <= 1) {
    Reschedule();
    return;
  }

  uint32_t vm_status[kMaxVmCount] = {};
  bool vm_online[kMaxVmCount] = {};
  uint64_t budget_total = 0;
  uint64_t ex_runtime = 0;

  for (size_t i = 0; i < n; ++i) {
    Vcpu& vcpu = *snapshot[i];
    const uint8_t vmid = vcpu.guest().vmid();
    if (vmid >= kMaxVmCount) {
      continue;
    }
    vm_status[vmid] = vcpu.GetSchedStatus();
    vm_online[vmid] = true;
    const uint64_t runtime = vcpu.PeriodRuntime();
    const uint64_t budget = vcpu.budget();
    budget_total += budget;
    if (runtime > budget) {
      ex_runtime += runtime - budget;
    }
  }

  uint64_t ex_remain = 0;
  if (budget_total < sched_period_) {
    ex_remain = sched_period_ - budget_total;
  }
  if (ex_remain > ex_runtime) {
    ex_remain -= ex_runtime;
  } else {
    ex_remain = 0;
  }

  uint64_t hint = 0;
  for (size_t i = 0; i < n; ++i) {
    Vcpu& vcpu = *snapshot[i];
    const uint8_t vmid = vcpu.guest().vmid();
    if (vmid >= kMaxVmCount || !vm_online[vmid]) {
      continue;
    }
    hint |= vcpu.AddSchedHint(ex_remain, vm_status[vmid]);
  }

  if (hint & kHintReschedule) {
    Reschedule();
  } else if (hint & kHintYield) {
    Yield();
  }
}

}  // namespace rooibok

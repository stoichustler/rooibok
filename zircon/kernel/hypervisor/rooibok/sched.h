// Copyright 2026 The Fuchsia Authors
//
// Use of this source code is governed by a MIT-style
// license that can be found in the LICENSE file or at
// https://opensource.org/licenses/MIT

#ifndef ZIRCON_KERNEL_HYPERVISOR_ROOIBOK_SCHED_H_
#define ZIRCON_KERNEL_HYPERVISOR_ROOIBOK_SCHED_H_

#include <kernel/spinlock.h>
#include <kernel/thread.h>
#include <kernel/timer.h>
#include <ktl/atomic.h>
#include <zircon/types.h>

#include <fbl/intrusive_double_list.h>

class Vcpu;

namespace rooibok {

// VCPU policy only. Pick-next stays in zircon/kernel/kernel/scheduler.cc.
//
//   VcpuGroup[pcpu]
//     period 5 ms          host Timer (EL1). VM-exits the guest via HCR.IMO.
//     budget 4 ms          this VCPU may burn this of the period
//     leftover 1 ms        host (debuglog / console / VMM)
//     AddSchedHint         only if two VCPUs share the pCPU
//           |
//           v
//   scheduler.cc           Fair pick-next
//
// kedge2 DTB is exclusive (UOS 0-1, AIBox 2-7): period timer is the guarantee.
// Shared-core hint / occupancy / guest peek are compiled idle until those land.

static constexpr uint8_t kMaxVmCount = 6;
static constexpr uint8_t kMaxVcpuCount = 8;

static constexpr zx_duration_mono_t kMinTimeSlice = ZX_USEC(500);
static constexpr zx_duration_mono_t kDefaultPeriod = ZX_MSEC(5);
static constexpr zx_duration_mono_t kDefaultBudget = ZX_MSEC(4);
static constexpr zx_duration_mono_t kRtSlice = ZX_USEC(200);
static constexpr zx_duration_mono_t kSpinLockSlice = ZX_USEC(200);
static constexpr zx_duration_mono_t kIpiTimeSlice = ZX_USEC(100);

static constexpr int kLowPriority = DEFAULT_PRIORITY - 2;
static constexpr int kNormalPriority = DEFAULT_PRIORITY;
static constexpr int kLooperPriority = DEFAULT_PRIORITY + 2;
static constexpr int kSpinLockPriority = DEFAULT_PRIORITY + 2;
static constexpr int kIrqPriority = DEFAULT_PRIORITY + 4;

enum {
  kHintReschedule = 0x1ull,
  kHintYield = 0x2ull,
};

enum {
  kModeOverload = 0,
  kModeNormal,
  kModeRt,
  kModePreemptDisable,
  kModeIrq,
  kModeVmCall,
  kModeMax,
};

enum {
  kStatusIrqPending = 0x1,
  kStatusIrqDisabled = 0x2,
  kStatusRunning = 0x4,
  kStatusReady = 0x8,
  kStatusIpiHandling = 0x10,
  kStatusRtRunning = 0x20,
  kStatusPreemptDisabled = 0x40,
  kStatusInIrq = 0x80,
};

// Fair weight only. Does not set a timeslice; Fair remainder is the slice.
void ApplyHint(Thread* thread, int priority);
void Reschedule();
void Yield();
zx_duration_mono_t RuntimeNs(Thread* thread);
thread_state State(Thread* thread);

// After a host IRQ VM-exit. EL2 ate the host tick; Reschedule so leftover
// host work on this pCPU can run. guest_irqs_masked is unused (always
// reschedule). No-op unless hard affinity is a single CPU.
void YieldOnHostIrq(bool guest_irqs_masked);

// One group per pCPU. VCPUs bound to that pCPU sit on vcpus_.
class VcpuGroup {
 public:
  static VcpuGroup* Get(uint32_t pcpu);
  static Vcpu* GetVcpu(uint8_t vmid, uint8_t vcpuid);

  void Add(Vcpu* vcpu);
  void Remove(Vcpu* vcpu);

  void OnResumePre();
  void MarkNeedSched();

  uint64_t period() const { return sched_period_; }
  uint32_t OnlineCount() const { return online_count_.load(ktl::memory_order_relaxed); }

 private:
  void SetOnline(bool online);
  void ArmPeriodTimer();
  void DisarmPeriodTimer();
  void RefillPeriod();
  static void PeriodTick(Timer* timer, zx_time_t now, void* arg);

  DECLARE_SPINLOCK(VcpuGroup) lock_;
  fbl::DoublyLinkedList<Vcpu*> vcpus_ TA_GUARDED(lock_);
  Timer period_timer_;
  uint64_t sched_period_ = kDefaultPeriod;
  ktl::atomic<uint32_t> online_count_{0};
  ktl::atomic<bool> need_sched_{false};
  ktl::atomic<bool> period_armed_{false};

  static VcpuGroup groups_[kMaxVcpuCount];
  static inline DECLARE_SPINLOCK(VcpuGroup) table_lock_;
  static Vcpu* table_[kMaxVmCount][kMaxVcpuCount] TA_GUARDED(table_lock_);
};

}  // namespace rooibok

#endif  // ZIRCON_KERNEL_HYPERVISOR_ROOIBOK_SCHED_H_

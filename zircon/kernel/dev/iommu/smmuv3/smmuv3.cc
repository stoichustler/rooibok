// Copyright 2026 The Fuchsia Authors
//
// Use of this source code is governed by a MIT-style
// license that can be found in the LICENSE file or at
// https://opensource.org/licenses/MIT

#include <dev/iommu/smmuv3.h>

#include <arch/ops.h>
#include <lib/arch/intrin.h>
#include <lib/zircon-internal/align.h>
#include <zircon/listnode.h>
#include <platform.h>
#include <platform/timer.h>
#include <trace.h>
#include <zircon/errors.h>
#include <zircon/syscalls/iommu.h>
#include <zircon/types.h>

#include <arch/aspace.h>
#include <arch/hypervisor.h>
#include <fbl/alloc_checker.h>
#include <kernel/lockdep.h>
#include <object/guest_dispatcher.h>
#include <vm/physmap.h>
#include <vm/pmm.h>
#include <vm/vm.h>
#include <vm/vm_aspace.h>

#include <ktl/enforce.h>

#define LOCAL_TRACE 0

namespace {

constexpr uint32_t kIdr0 = 0x0;
constexpr uint32_t kIdr1 = 0x4;
constexpr uint32_t kIdr0Cohacc = 1u << 4;

constexpr uint32_t kCr0 = 0x20;
constexpr uint32_t kCr0Ack = 0x24;
constexpr uint32_t kCr0CmdqEn = 1u << 3;
constexpr uint32_t kCr0SmmuEn = 1u << 0;

constexpr uint32_t kCr1 = 0x28;
constexpr uint32_t kCr2 = 0x2c;
constexpr uint32_t kGbpa = 0x44;
constexpr uint32_t kGbpaUpdate = 1u << 31;
constexpr uint32_t kGbpaAbort = 1u << 20;
constexpr uint32_t kGerror = 0x60;

constexpr uint32_t kStrtabBase = 0x80;
constexpr uint32_t kStrtabBaseCfg = 0x88;
constexpr uint32_t kCmdqBase = 0x90;
constexpr uint32_t kCmdqProd = 0x98;
constexpr uint32_t kCmdqCons = 0x9c;

constexpr uint32_t kCmdqOpCfgiSte = 0x3;
constexpr uint32_t kCmdqOpCfgiAll = 0x4;
constexpr uint32_t kCmdqOpTlbiNsnhAll = 0x30;
constexpr uint32_t kCmdqOpCmdSync = 0x46;
constexpr uint32_t kCmdqConsErrShift = 24;
constexpr uint32_t kCmdqConsErrMask = 0x7fu << kCmdqConsErrShift;
// Linux CMD_SYNC: CS=SEV, MSH=ISH, MSIATTR=OIWB (MMU-600 treats CS=SEV alone as ILL).
constexpr uint64_t kCmdSync = kCmdqOpCmdSync | (2ull << 12) | (3ull << 22) | (0xfull << 24);

constexpr uint32_t kSteDwords = 8;
constexpr uint64_t kSte0V = 1ull << 0;
constexpr uint64_t kSte0CfgBypass = 4ull << 1;

constexpr uint32_t kStrtabFmt2lvl = 1;
constexpr uint64_t kQBaseRwa = 1ull << 62;
constexpr uint64_t kStrtabBaseRa = 1ull << 62;

// CR1: TABLE/QUEUE SH=ISH, OC/IC=WB (same encoding as Linux CR1_CACHE_WB).
constexpr uint32_t kCr1IshWb = (1u << 10) | (1u << 8) | (1u << 6) | (1u << 4) | (1u << 2) | (1u << 0);
constexpr uint32_t kCr2PtmRecinvsid = (1u << 2) | (1u << 1);

constexpr zx_duration_mono_t kTimeoutNs = ZX_MSEC(100);

uint32_t Read32(volatile uint32_t* regs, uint32_t off) { return regs[off / 4]; }
void Write32(volatile uint32_t* regs, uint32_t off, uint32_t val) { regs[off / 4] = val; }
void Write64(volatile uint32_t* regs, uint32_t off, uint64_t val) {
  auto* p = reinterpret_cast<volatile uint64_t*>(reinterpret_cast<volatile uint8_t*>(regs) + off);
  *p = val;
}

zx_status_t WaitEq(volatile uint32_t* regs, uint32_t off, uint32_t val) {
  const zx_instant_mono_t start = current_mono_time();
  while (Read32(regs, off) != val) {
    if (current_mono_time() - start > kTimeoutNs) {
      dprintf(INFO, "SMMUv3: wait 0x%x want 0x%x got 0x%x\n", off, val, Read32(regs, off));
      return ZX_ERR_TIMED_OUT;
    }
    arch::Yield();
  }
  return ZX_OK;
}

void Clean(const void* p, size_t len) {
  arch_clean_cache_range(reinterpret_cast<vaddr_t>(p), len);
}

zx_status_t AllocPages(size_t size, void** va, paddr_t* pa) {
  size = ROUNDUP_PAGE_SIZE(size);
  const size_t count = size / PAGE_SIZE;
  list_node list = LIST_INITIAL_VALUE(list);
  zx_status_t status = pmm_alloc_contiguous(count, 0, PAGE_SIZE_SHIFT, pa, &list);
  if (status != ZX_OK) {
    return status;
  }
  *va = paddr_to_physmap(*pa);
  memset(*va, 0, size);
  Clean(*va, size);
  return ZX_OK;
}

}  // namespace

zx_status_t ArmSmmuv3::Create(ktl::unique_ptr<const uint8_t[]> desc, size_t desc_len,
                              fbl::RefPtr<Iommu>* out) {
  if (desc_len != sizeof(zx_iommu_desc_smmuv3_t)) {
    return ZX_ERR_INVALID_ARGS;
  }
  const auto* param = reinterpret_cast<const zx_iommu_desc_smmuv3_t*>(desc.get());
  if (param->mmio_phys == 0 || param->mmio_size == 0) {
    return ZX_ERR_INVALID_ARGS;
  }

  fbl::AllocChecker ac;
  auto instance = fbl::AdoptRef(new (&ac) ArmSmmuv3());
  if (!ac.check()) {
    return ZX_ERR_NO_MEMORY;
  }
  zx_status_t status = instance->Init(param->mmio_phys, param->mmio_size);
  if (status != ZX_OK) {
    return status;
  }
  *out = ktl::move(instance);
  return ZX_OK;
}

zx_status_t ArmSmmuv3::Init(paddr_t mmio_phys, size_t mmio_size) {
  mmio_phys_ = mmio_phys;
  mmio_size_ = mmio_size;
  void* va = nullptr;
  zx_status_t status = VmAspace::kernel_aspace()->AllocPhysical(
      "smmuv3", mmio_size, &va, PAGE_SIZE_SHIFT, mmio_phys, 0,
      ARCH_MMU_FLAG_UNCACHED | ARCH_MMU_FLAG_PERM_READ | ARCH_MMU_FLAG_PERM_WRITE);
  if (status != ZX_OK) {
    return status;
  }
  regs_ = static_cast<volatile uint32_t*>(va);

  const uint32_t idr0 = Read32(regs_, kIdr0);
  const uint32_t idr1 = Read32(regs_, kIdr1);
  if (idr0 == 0 || idr0 == 0xffffffffu) {
    dprintf(INFO, "SMMUv3: IDR0=0x%x IDR1=0x%x (clocks/reset)\n", idr0, idr1);
    return ZX_ERR_IO;
  }
  dprintf(INFO, "SMMUv3: IDR0=0x%x IDR1=0x%x\n", idr0, idr1);

  // Clear GBPA abort so bypassed streams can DMA until STEs are programmed.
  uint32_t gbpa = Read32(regs_, kGbpa);
  gbpa &= ~kGbpaAbort;
  gbpa |= kGbpaUpdate;
  Write32(regs_, kGbpa, gbpa);
  status = WaitEq(regs_, kGbpa, gbpa & ~kGbpaUpdate);
  if (status != ZX_OK) {
    dprintf(INFO, "SMMUv3: GBPA wait 0x%x\n", Read32(regs_, kGbpa));
  }

  status = WriteCr0(0);
  if (status != ZX_OK) {
    return status;
  }
  // ISH + WB only when IDR0.COHACC says the SMMU can snoop caches.
  if (idr0 & kIdr0Cohacc) {
    Write32(regs_, kCr1, kCr1IshWb);
  } else {
    Write32(regs_, kCr1, 0);
  }
  Write32(regs_, kCr2, kCr2PtmRecinvsid);

  status = InitQueues();
  if (status != ZX_OK) {
    return status;
  }

  status = WriteCr0(kCr0CmdqEn);
  if (status != ZX_OK) {
    return status;
  }
  status = Cmd(kCmdqOpCfgiAll, 31ull);  // RANGE=31 in cmd[1]
  if (status != ZX_OK) {
    return status;
  }
  status = Cmd(kCmdqOpTlbiNsnhAll, 0);
  if (status != ZX_OK) {
    return status;
  }
  // No event queue: do not set EVTQEN.
  status = WriteCr0(kCr0SmmuEn | kCr0CmdqEn);
  if (status != ZX_OK) {
    return status;
  }
  dprintf(INFO, "SMMUv3: mmu600_pcie 0x%lx+0x%zx on\n", mmio_phys_, mmio_size_);
  return ZX_OK;
}

zx_status_t ArmSmmuv3::InitQueues() {
  void* va = nullptr;
  zx_status_t status = AllocPages(static_cast<size_t>(1u << cmdq_log2_) * 16, &va, &cmdq_phys_);
  if (status != ZX_OK) {
    return status;
  }
  cmdq_ = static_cast<uint64_t*>(va);
  Write64(regs_, kCmdqBase, (cmdq_phys_ & ~0x1full) | kQBaseRwa | cmdq_log2_);
  Write32(regs_, kCmdqProd, 0);
  Write32(regs_, kCmdqCons, 0);

  const uint32_t l1_entries = 1u << (16 - strtab_split_);
  status = AllocPages(l1_entries * 8, &va, &strtab_phys_);
  if (status != ZX_OK) {
    return status;
  }
  strtab_ = static_cast<uint64_t*>(va);
  strtab_entries_ = 1u << 16;
  const uint32_t cfg = (kStrtabFmt2lvl << 16) | (strtab_split_ << 6) | 16;
  Write64(regs_, kStrtabBase, (strtab_phys_ & ~0x3full) | kStrtabBaseRa);
  Write32(regs_, kStrtabBaseCfg, cfg);
  return ZX_OK;
}

zx_status_t ArmSmmuv3::WriteCr0(uint32_t val) {
  Write32(regs_, kCr0, val);
  return WaitEq(regs_, kCr0Ack, val);
}

zx_status_t ArmSmmuv3::Cmd(uint64_t cmd0, uint64_t cmd1) {
  const uint32_t mask = (1u << cmdq_log2_) - 1;
  const zx_instant_mono_t start = current_mono_time();
  while (true) {
    const uint32_t cons = Read32(regs_, kCmdqCons);
    const bool full =
        ((cmdq_prod_ & mask) == (cons & mask)) && ((cmdq_prod_ ^ cons) & (1u << cmdq_log2_));
    if (!full) {
      break;
    }
    if (current_mono_time() - start > kTimeoutNs) {
      dprintf(INFO, "SMMUv3: cmdq full prod=0x%x cons=0x%x\n", cmdq_prod_, cons);
      return ZX_ERR_TIMED_OUT;
    }
    arch::Yield();
  }
  const uint32_t idx = cmdq_prod_ & mask;
  cmdq_[idx * 2] = cmd0;
  cmdq_[idx * 2 + 1] = cmd1;
  Clean(&cmdq_[idx * 2], 16);
  cmdq_prod_++;

  const uint32_t sync_idx = cmdq_prod_ & mask;
  cmdq_[sync_idx * 2] = kCmdSync;
  cmdq_[sync_idx * 2 + 1] = 0;
  Clean(&cmdq_[sync_idx * 2], 16);
  cmdq_prod_++;
  // IDR0.COHACC is 0: SMMU cannot snoop. Clean before ringing PROD.
  __dsb(ARM_MB_SY);
  Write32(regs_, kCmdqProd, (cmdq_prod_ & mask) | ((cmdq_prod_ & (1u << cmdq_log2_)) ? (1u << cmdq_log2_) : 0));

  const zx_instant_mono_t wait = current_mono_time();
  while (true) {
    const uint32_t cons = Read32(regs_, kCmdqCons);
    if (cons & kCmdqConsErrMask) {
      const uint32_t err_idx = cons & mask;
      dprintf(INFO, "SMMUv3: cmdq err prod=0x%x cons=0x%x gerror=0x%x cmd=0x%lx 0x%lx\n",
              cmdq_prod_, cons, Read32(regs_, kGerror), cmdq_[err_idx * 2],
              cmdq_[err_idx * 2 + 1]);
      return ZX_ERR_IO;
    }
    if ((cons & mask) == (cmdq_prod_ & mask) &&
        ((cons ^ cmdq_prod_) & (1u << cmdq_log2_)) == 0) {
      return ZX_OK;
    }
    if (current_mono_time() - wait > kTimeoutNs) {
      dprintf(INFO, "SMMUv3: cmd sync prod=0x%x cons=0x%x gerror=0x%x cmd0=0x%lx cmd1=0x%lx\n",
              cmdq_prod_, cons, Read32(regs_, kGerror), cmd0, cmd1);
      return ZX_ERR_TIMED_OUT;
    }
    arch::Yield();
  }
}

zx_status_t ArmSmmuv3::SyncSte(uint32_t sid) {
  // CFGI_STE leaf.
  return Cmd(kCmdqOpCfgiSte | (static_cast<uint64_t>(sid) << 32), 1ull);
}

uint64_t* ArmSmmuv3::StePtr(uint32_t sid) {
  if (sid >= strtab_entries_) {
    return nullptr;
  }
  const uint32_t l1 = sid >> strtab_split_;
  uint64_t desc = strtab_[l1];
  if (desc == 0) {
    void* table = nullptr;
    paddr_t pa = 0;
    if (AllocPages(PAGE_SIZE, &table, &pa) != ZX_OK) {
      return nullptr;
    }
    const uint64_t span = strtab_split_ + 1;
    desc = pa | span;
    strtab_[l1] = desc;
    Clean(&strtab_[l1], sizeof(desc));
  }
  const uint32_t idx = sid & ((1u << strtab_split_) - 1);
  auto* base = static_cast<uint64_t*>(paddr_to_physmap(desc & ~0x3full));
  return base + idx * kSteDwords;
}

zx_status_t ArmSmmuv3::SetGuest(fbl::RefPtr<GuestDispatcher> guest) {
  if (!guest) {
    return ZX_ERR_INVALID_ARGS;
  }
  ArchVmAspace& aspace = guest->guest().AddressSpace().arch_aspace();
  Guard<Mutex> guard{&lock_};
  s2_ttb_ = aspace.arch_table_phys();
  vmid_ = aspace.arch_asid();
  dprintf(INFO, "SMMUv3: guest s2_ttb=0x%lx vmid=%u\n", s2_ttb_, vmid_);
  return ZX_OK;
}

zx_status_t ArmSmmuv3::AttachSid(uint32_t sid) {
  Guard<Mutex> guard{&lock_};
  return AttachLocked(sid);
}

zx_status_t ArmSmmuv3::AttachLocked(uint32_t sid) {
  if (s2_ttb_ == 0) {
    return ZX_ERR_BAD_STATE;
  }
  if (attached_.find(sid) != attached_.end()) {
    return ZX_ERR_ALREADY_EXISTS;
  }
  uint64_t* dst = StePtr(sid);
  if (!dst) {
    return ZX_ERR_NO_MEMORY;
  }

  // Identity GPA=HPA: bypass, not S2_TRANS. IDR0.COHACC=0 so SMMU cannot
  // snoop; S2 walks of VTTBR miss guest DRAM. Bypass matches SMMU-off.
  uint64_t ent[kSteDwords] = {};
  ent[0] = kSte0V | kSte0CfgBypass;

  for (uint32_t i = 1; i < kSteDwords; ++i) {
    dst[i] = ent[i];
  }
  Clean(dst, kSteDwords * sizeof(uint64_t));
  zx_status_t status = SyncSte(sid);
  if (status != ZX_OK) {
    return status;
  }
  dst[0] = ent[0];
  Clean(dst, sizeof(uint64_t));
  status = SyncSte(sid);
  if (status != ZX_OK) {
    dst[0] = 0;
    return status;
  }

  fbl::AllocChecker ac;
  auto node = ktl::make_unique<AttachedSid>(&ac, sid);
  if (!ac.check()) {
    return ZX_ERR_NO_MEMORY;
  }
  attached_.insert(ktl::move(node));
  return ZX_OK;
}

bool ArmSmmuv3::IsValidBusTxnId(uint64_t bus_txn_id) const {
  return bus_txn_id < strtab_entries_;
}

zx::result<uint64_t> ArmSmmuv3::Map(uint64_t, const fbl::RefPtr<VmObject>&, uint64_t, size_t,
                                    uint32_t) {
  return zx::error(ZX_ERR_NOT_SUPPORTED);
}
zx::result<uint64_t> ArmSmmuv3::MapContiguous(uint64_t, const fbl::RefPtr<VmObject>&, uint64_t,
                                              size_t, uint32_t) {
  return zx::error(ZX_ERR_NOT_SUPPORTED);
}
zx_status_t ArmSmmuv3::QueryAddress(uint64_t, const fbl::RefPtr<VmObject>&, uint64_t, uint64_t,
                                    size_t, dev_vaddr_t*, size_t*) {
  return ZX_ERR_NOT_SUPPORTED;
}
zx_status_t ArmSmmuv3::Unmap(uint64_t, uint64_t, size_t) { return ZX_OK; }
zx_status_t ArmSmmuv3::ClearMappingsForBusTxnId(uint64_t) { return ZX_OK; }
uint64_t ArmSmmuv3::minimum_contiguity(uint64_t) { return PAGE_SIZE; }
uint64_t ArmSmmuv3::aspace_size(uint64_t) { return UINT64_MAX; }

ArmSmmuv3::~ArmSmmuv3() {}

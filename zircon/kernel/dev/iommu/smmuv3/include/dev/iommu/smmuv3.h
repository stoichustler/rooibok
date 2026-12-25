// Copyright 2026 The Fuchsia Authors
//
// Use of this source code is governed by a MIT-style
// license that can be found in the LICENSE file or at
// https://opensource.org/licenses/MIT

#ifndef ZIRCON_KERNEL_DEV_IOMMU_SMMUV3_INCLUDE_DEV_IOMMU_SMMUV3_H_
#define ZIRCON_KERNEL_DEV_IOMMU_SMMUV3_INCLUDE_DEV_IOMMU_SMMUV3_H_

#include <zircon/compiler.h>
#include <zircon/syscalls/iommu.h>
#include <zircon/types.h>

#include <dev/iommu.h>
#include <fbl/intrusive_wavl_tree.h>
#include <fbl/macros.h>
#include <fbl/ref_ptr.h>
#include <kernel/mutex.h>
#include <ktl/unique_ptr.h>

class GuestDispatcher;

// Host-owned ARM SMMUv3. Identity DMA: STE CFG=S2_TRANS, S2TTB = guest VTTBR.
class ArmSmmuv3 final : public Iommu {
 public:
  static zx_status_t Create(ktl::unique_ptr<const uint8_t[]> desc, size_t desc_len,
                            fbl::RefPtr<Iommu>* out);

  bool IsValidBusTxnId(uint64_t bus_txn_id) const final;

  zx::result<uint64_t> Map(uint64_t bus_txn_id, const fbl::RefPtr<VmObject>& vmo,
                           uint64_t vmo_offset, size_t size, uint32_t perms) final;
  zx::result<uint64_t> MapContiguous(uint64_t bus_txn_id, const fbl::RefPtr<VmObject>& vmo,
                                     uint64_t vmo_offset, size_t size, uint32_t perms) final;
  zx_status_t QueryAddress(uint64_t bus_txn_id, const fbl::RefPtr<VmObject>& vmo,
                           uint64_t map_token, uint64_t map_offset, size_t size, dev_vaddr_t* vaddr,
                           size_t* mapped_len) final;
  zx_status_t Unmap(uint64_t bus_txn_id, uint64_t map_token, size_t size) final;
  zx_status_t ClearMappingsForBusTxnId(uint64_t bus_txn_id) final;
  uint64_t minimum_contiguity(uint64_t bus_txn_id) final;
  uint64_t aspace_size(uint64_t bus_txn_id) final;

  zx_status_t SetGuest(fbl::RefPtr<GuestDispatcher> guest) final;
  zx_status_t AttachSid(uint32_t sid) final;

  ~ArmSmmuv3() final;

  DISALLOW_COPY_ASSIGN_AND_MOVE(ArmSmmuv3);

 private:
  struct AttachedSid : public fbl::WAVLTreeContainable<ktl::unique_ptr<AttachedSid>> {
    explicit AttachedSid(uint32_t sid) : sid(sid) {}
    uint32_t GetKey() const { return sid; }
    uint32_t sid;
  };

  ArmSmmuv3() = default;

  zx_status_t Init(paddr_t mmio_phys, size_t mmio_size);
  zx_status_t InitQueues();
  zx_status_t WriteCr0(uint32_t val);
  zx_status_t Cmd(uint64_t cmd0, uint64_t cmd1);
  zx_status_t SyncSte(uint32_t sid);
  uint64_t* StePtr(uint32_t sid);
  zx_status_t AttachLocked(uint32_t sid) TA_REQ(lock_);

  volatile uint32_t* regs_ = nullptr;
  paddr_t mmio_phys_ = 0;
  size_t mmio_size_ = 0;

  uint32_t cmdq_log2_ = 8;
  uint32_t cmdq_prod_ = 0;
  uint64_t* cmdq_ = nullptr;
  paddr_t cmdq_phys_ = 0;

  uint64_t* strtab_ = nullptr;
  paddr_t strtab_phys_ = 0;
  uint32_t strtab_split_ = 6;
  uint32_t strtab_entries_ = 1u << 16;

  uint16_t vmid_ = 0;
  paddr_t s2_ttb_ = 0;

  DECLARE_MUTEX(ArmSmmuv3) lock_;
  fbl::WAVLTree<uint32_t, ktl::unique_ptr<AttachedSid>> attached_ TA_GUARDED(lock_);
};

#endif  // ZIRCON_KERNEL_DEV_IOMMU_SMMUV3_INCLUDE_DEV_IOMMU_SMMUV3_H_

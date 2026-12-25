// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_VMM_VMID_H_
#define SRC_ROOIBOK_VMM_VMID_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

enum class GuestKind : int32_t {
  Aibox = 0,
  Uos = 1,
};

constexpr int32_t kAiboxVmid = static_cast<int32_t>(GuestKind::Aibox);
constexpr int32_t kUosVmid = static_cast<int32_t>(GuestKind::Uos);

constexpr int32_t Vmid(GuestKind kind) { return static_cast<int32_t>(kind); }

// Virt GIC overlays the SoC GIC PAs (guest DTB `interrupt-controller@fe600000`).
constexpr uint64_t kRooibokGicdPhysBase = 0xfe600000;
constexpr uint64_t kRooibokGicdSize = 0x10000;
constexpr uint64_t kRooibokGicrPhysBase = 0xfe680000;
constexpr uint64_t kRooibokGicrStride = 0x20000;
constexpr uint64_t kRooibokGicrWindow = kRooibokGicrStride * 8;

// Earlycon PL011 (optional). Product cmdline is console=vmlog0.
// virtio-mmio hvc0 is a TTY (rbk vcon), not a printk console.
constexpr uint64_t kRooibokPl011PhysBase = 0xffff32000;
constexpr uint64_t kRooibokPl011Size = 0x1000;

// Virtio-mmio console (hvc0). Page after PL011. GIC SPI 0 = IRQ 32.
constexpr uint64_t kRooibokVirtioMmioPhysBase = 0xffff33000;
constexpr uint64_t kRooibokVirtioMmioSize = 0x1000;
constexpr uint32_t kRooibokVirtioMmioIrq = 32;

// Virtio-mmio vsock. Page after console. GIC SPI 1 = IRQ 33.
constexpr uint64_t kRooibokVirtioVsockPhysBase = 0xffff34000;
constexpr uint64_t kRooibokVirtioVsockSize = 0x1000;
constexpr uint32_t kRooibokVirtioVsockIrq = 33;

// virtio-vsock CIDs. Host is 2 (fuchsia.virtualization HOST_CID).
constexpr uint32_t kRooibokHostCid = 2;
constexpr uint32_t kRooibokUosCid = 3;
constexpr uint32_t kRooibokAiboxCid = 4;

constexpr uint32_t GuestCid(GuestKind kind) {
  switch (kind) {
    case GuestKind::Aibox:
      return kRooibokAiboxCid;
    case GuestKind::Uos:
      return kRooibokUosCid;
  }
  return 0;
}

// Guest SMC (ARM DEN 0028 SiP, 32-bit fast). Guest printk kicks the host
// after writing the DRAM ring. x1 is the VMID.
constexpr uint64_t kRooibokSmcVmlogNotify = 0x82000010;

// Last 1 MiB of the first guest DRAM bank (see GuestLkAperture).
constexpr uint64_t kVmlogBufferSize = 0x100000;
// Breadcrumbs at vmlog GPA while `sz` is still 0.
constexpr uint32_t kVmlogEarlyMark = 0x4c4b5652;  // 'RVKL' arm64_reset
constexpr uint32_t kVmlogMapMark = 0x504d5652;    // 'RVMP' page tables built
constexpr uint32_t kVmlogMmuMark = 0x554d5652;    // 'RVMU' MMU on, high VA

// Guest DRAM window and bootloader load addresses from host DTB `/rooibok`.
// InitResvGuestDram identity-maps each `regions[]` entry (GPA = HPA). `mem_base` /
// `mem_size` are the first bank (vmlog sits at the end of GuestLkAperture).
struct GuestRamRegion {
  uint64_t base = 0;
  uint64_t size = 0;
};

// Identity-map MMIO window (GPA = HPA). Optional host SPI vectors for the
// virt GIC. DTB `/rooibok/*/vmem` children, not guest-kind branches.
struct GuestVmem {
  std::string name;
  uint64_t base = 0;
  uint64_t size = 0;
  std::vector<uint32_t> irqs;
};

constexpr uint32_t kSchedPolicyDefault = 0;
constexpr uint32_t kSchedPolicyYield = 1;

struct GuestRam {
  std::vector<GuestRamRegion> regions;
  uint64_t mem_base = 0;
  uint64_t mem_size = 0;
  uint64_t kernel = 0;
  uint64_t kernel_max = 0;
  uint64_t ramdisk = 0;
  uint64_t ramdisk_max = 0;
  uint64_t dtb = 0;
  uint64_t dtb_max = 0;
  uint64_t fit = 0;
  uint64_t fit_max = 0;
  std::string fit_name;
  uint32_t vcpu_count = 0;
  std::vector<uint32_t> pcpu;
  uint32_t sched_policy = kSchedPolicyDefault;
  std::vector<GuestVmem> vmem;
  uint64_t smmu_base = 0;
  uint64_t smmu_size = 0;
  // DTB `stream-ids`: either SID list, or one <base count> pair (count > 1).
  std::vector<uint32_t> smmu_sids;
};

// First-bank window used for vmlog. Not the full reserved DRAM (aibox DRAM is
// split around SoC MMIO).
constexpr uint64_t GuestLkAperture(GuestKind kind) {
  switch (kind) {
    case GuestKind::Aibox:
      return 0x10000000;
    case GuestKind::Uos:
      return 0x08000000;
  }
  return 0;
}

// Host DTB `/rooibok` child for `kind` (`compatible = "rooibok,uos|aibox"`).
std::optional<GuestRam> GuestDram(GuestKind kind);

inline uint64_t VmlogGpa(const GuestRam& ram, GuestKind kind) {
  return ram.mem_base + GuestLkAperture(kind) - kVmlogBufferSize;
}

constexpr const char* GuestKindName(GuestKind kind) {
  switch (kind) {
    case GuestKind::Aibox:
      return "aibox";
    case GuestKind::Uos:
      return "uos";
  }
  return "unknown";
}

inline std::optional<GuestKind> GuestKindFromCmdline(std::string_view cmdline) {
  constexpr std::string_view kKey = "rooibok.guest=";
  while (!cmdline.empty()) {
    const size_t tok_end = cmdline.find(' ');
    const std::string_view tok = cmdline.substr(0, tok_end);
    if (tok.size() > kKey.size() && tok.substr(0, kKey.size()) == kKey) {
      const std::string_view value = tok.substr(kKey.size());
      if (value == "aibox") {
        return GuestKind::Aibox;
      }
      if (value == "uos") {
        return GuestKind::Uos;
      }
    }
    if (tok_end == std::string_view::npos) {
      break;
    }
    cmdline.remove_prefix(tok_end + 1);
  }
  return std::nullopt;
}

#endif  // SRC_ROOIBOK_VMM_VMID_H_

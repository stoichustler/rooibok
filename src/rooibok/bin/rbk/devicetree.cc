// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/bin/rbk/vmid.h"

#include <fuchsia/boot/cpp/fidl.h>
#include <lib/fdio/directory.h>
#include <lib/syslog/cpp/macros.h>
#include <lib/zbi-format/zbi.h>
#include <lib/zx/vmar.h>
#include <lib/zx/vmo.h>
#include <zircon/process.h>
#include <zircon/syscalls.h>

#include <algorithm>
#include <string_view>

__BEGIN_CDECLS
#include <libfdt.h>
__END_CDECLS

namespace {

struct Cache {
  bool parsed = false;
  std::optional<GuestRam> uos;
  std::optional<GuestRam> aibox;
};

Cache g_cache;

std::string NodeBasename(const char* name) {
  if (!name) {
    return {};
  }
  std::string_view view(name);
  const size_t at = view.find('@');
  if (at != std::string_view::npos) {
    view = view.substr(0, at);
  }
  return std::string(view);
}

bool PropAddrSize(const void* fdt, int node, const char* prop, uint64_t* addr, uint64_t* size) {
  int len = 0;
  const fdt32_t* p = static_cast<const fdt32_t*>(fdt_getprop(fdt, node, prop, &len));
  if (!p || len < 0) {
    return false;
  }
  if (len == static_cast<int>(4 * sizeof(fdt32_t))) {
    *addr = (static_cast<uint64_t>(fdt32_to_cpu(p[0])) << 32) | fdt32_to_cpu(p[1]);
    *size = (static_cast<uint64_t>(fdt32_to_cpu(p[2])) << 32) | fdt32_to_cpu(p[3]);
    return true;
  }
  if (len == static_cast<int>(2 * sizeof(fdt32_t))) {
    *addr = fdt32_to_cpu(p[0]);
    *size = fdt32_to_cpu(p[1]);
    return true;
  }
  return false;
}

constexpr uint64_t kIpaLimit = 1ull << 36;
constexpr uint64_t kPciEcamBase = 0x808100000;
constexpr uint64_t kPciEcamSize = 0x100000;
constexpr uint64_t kPciMmioBarBase = 0x808200000;
constexpr uint64_t kPciMmioBarSize = 0x100000;
constexpr uint32_t kMaxSpi = 1024;
#if __aarch64__
constexpr uint32_t kMaxVcpus = 8;
#else
constexpr uint32_t kMaxVcpus = 64;
#endif

bool Overlaps(uint64_t a, uint64_t asz, uint64_t b, uint64_t bsz) {
  if (asz == 0 || bsz == 0) {
    return false;
  }
  const uint64_t a_end = a + asz;
  const uint64_t b_end = b + bsz;
  return a < b_end && b < a_end;
}

bool ParseU32(const void* fdt, int node, const char* prop, uint32_t* out) {
  int len = 0;
  const fdt32_t* p = static_cast<const fdt32_t*>(fdt_getprop(fdt, node, prop, &len));
  if (!p || len != static_cast<int>(sizeof(fdt32_t))) {
    return false;
  }
  *out = fdt32_to_cpu(*p);
  return true;
}

bool ParseDram(const void* fdt, int node, GuestRam* ram) {
  int len = 0;
  const fdt32_t* p = static_cast<const fdt32_t*>(fdt_getprop(fdt, node, "dram", &len));
  if (!p || len < 0) {
    return false;
  }
  const int cells = len / static_cast<int>(sizeof(fdt32_t));
  if (cells == 2) {
    const uint64_t size = fdt32_to_cpu(p[1]);
    if (size == 0) {
      return false;
    }
    ram->regions.push_back({fdt32_to_cpu(p[0]), size});
  } else if (cells >= 4 && (cells % 4) == 0) {
    for (int i = 0; i < cells; i += 4) {
      const uint64_t addr =
          (static_cast<uint64_t>(fdt32_to_cpu(p[i])) << 32) | fdt32_to_cpu(p[i + 1]);
      const uint64_t size =
          (static_cast<uint64_t>(fdt32_to_cpu(p[i + 2])) << 32) | fdt32_to_cpu(p[i + 3]);
      if (size == 0) {
        continue;
      }
      ram->regions.push_back({addr, size});
    }
  } else {
    return false;
  }
  if (ram->regions.empty()) {
    return false;
  }
  ram->mem_base = ram->regions[0].base;
  ram->mem_size = ram->regions[0].size;
  return true;
}

std::optional<GuestRam> ParseGuest(const void* fdt, int node) {
  GuestRam ram;
  if (!ParseDram(fdt, node, &ram)) {
    FX_LOGS(ERROR) << "rooibok guest node missing dram";
    return std::nullopt;
  }

  const int load = fdt_subnode_offset(fdt, node, "load");
  if (load < 0) {
    FX_LOGS(ERROR) << "rooibok guest node missing load";
    return std::nullopt;
  }

  int child;
  fdt_for_each_subnode(child, fdt, load) {
    const char* name = fdt_get_name(fdt, child, nullptr);
    const std::string label = NodeBasename(name);
    uint64_t pa = 0;
    uint64_t size = 0;
    if (!PropAddrSize(fdt, child, "reg", &pa, &size) || pa == 0) {
      continue;
    }
    if (label == "kernel") {
      ram.kernel = pa;
      ram.kernel_max = size;
    } else if (label == "ramdisk") {
      ram.ramdisk = pa;
      ram.ramdisk_max = size;
    } else if (label == "dtb") {
      ram.dtb = pa;
      ram.dtb_max = size;
    } else if (label == "uos" || label == "aibox") {
      ram.fit = pa;
      ram.fit_max = size;
      ram.fit_name = label;
    }
  }
  if (ram.kernel == 0 || ram.kernel_max == 0) {
    FX_LOGS(ERROR) << "rooibok load missing kernel";
    return std::nullopt;
  }
  if (ram.ramdisk == 0 || ram.ramdisk_max == 0) {
    FX_LOGS(ERROR) << "rooibok load missing ramdisk";
    return std::nullopt;
  }
  if (ram.dtb == 0 || ram.dtb_max == 0) {
    FX_LOGS(ERROR) << "rooibok load missing dtb";
    return std::nullopt;
  }
  if (ram.fit == 0 || ram.fit_max == 0 || ram.fit_name.empty()) {
    FX_LOGS(ERROR) << "rooibok load missing uos/aibox";
    return std::nullopt;
  }

  if (!ParseU32(fdt, node, "vcpu", &ram.vcpu_count) || ram.vcpu_count == 0 ||
      ram.vcpu_count > kMaxVcpus) {
    FX_LOGS(ERROR) << "rooibok guest node missing or invalid vcpu";
    return std::nullopt;
  }
  const uint32_t ncpus = zx_system_get_num_cpus();
  if (ram.vcpu_count > ncpus) {
    FX_LOGS(ERROR) << "rooibok vcpu=" << ram.vcpu_count << " exceeds host cpus=" << ncpus;
    return std::nullopt;
  }

  int pcpu_len = 0;
  const fdt32_t* pcpu_prop =
      static_cast<const fdt32_t*>(fdt_getprop(fdt, node, "pcpu", &pcpu_len));
  if (!pcpu_prop || pcpu_len != static_cast<int>(ram.vcpu_count * sizeof(fdt32_t))) {
    FX_LOGS(ERROR) << "rooibok guest node missing or invalid pcpu";
    return std::nullopt;
  }
  ram.pcpu.reserve(ram.vcpu_count);
  for (uint32_t i = 0; i < ram.vcpu_count; ++i) {
    const uint32_t cpu = fdt32_to_cpu(pcpu_prop[i]);
    if (cpu >= ncpus) {
      FX_LOGS(ERROR) << "rooibok pcpu[" << i << "]=" << cpu << " >= ncpus=" << ncpus;
      return std::nullopt;
    }
    if (std::find(ram.pcpu.begin(), ram.pcpu.end(), cpu) != ram.pcpu.end()) {
      FX_LOGS(ERROR) << "rooibok pcpu duplicate " << cpu;
      return std::nullopt;
    }
    ram.pcpu.push_back(cpu);
  }

  uint32_t policy = kSchedPolicyDefault;
  if (ParseU32(fdt, node, "sched-policy", &policy)) {
    if (policy != kSchedPolicyDefault && policy != kSchedPolicyYield) {
      FX_LOGS(WARNING) << "rooibok sched-policy=" << policy << " reserved; using 0";
      policy = kSchedPolicyDefault;
    }
    ram.sched_policy = policy;
  }

  const int vmem = fdt_subnode_offset(fdt, node, "vmem");
  if (vmem >= 0) {
    const uint32_t page_size = zx_system_get_page_size();
    int child;
    fdt_for_each_subnode(child, fdt, vmem) {
      const char* name = fdt_get_name(fdt, child, nullptr);
      GuestVmem window;
      window.name = NodeBasename(name);
      if (!PropAddrSize(fdt, child, "reg", &window.base, &window.size) || window.size == 0) {
        FX_LOGS(ERROR) << "rooibok vmem " << window.name << " missing reg";
        return std::nullopt;
      }
      if ((window.base % page_size) != 0 || (window.size % page_size) != 0) {
        FX_LOGS(ERROR) << "rooibok vmem " << window.name << " not page-aligned";
        return std::nullopt;
      }
      if (window.base >= kIpaLimit || window.size > kIpaLimit - window.base) {
        FX_LOGS(ERROR) << "rooibok vmem " << window.name << " exceeds 36-bit IPA";
        return std::nullopt;
      }
      if (Overlaps(window.base, window.size, kRooibokGicdPhysBase, kRooibokGicdSize) ||
          Overlaps(window.base, window.size, kRooibokGicrPhysBase, kRooibokGicrWindow) ||
          Overlaps(window.base, window.size, kRooibokPl011PhysBase, kRooibokPl011Size) ||
          Overlaps(window.base, window.size, kRooibokVirtioMmioPhysBase, kRooibokVirtioMmioSize) ||
          Overlaps(window.base, window.size, kPciEcamBase, kPciEcamSize) ||
          Overlaps(window.base, window.size, kPciMmioBarBase, kPciMmioBarSize)) {
        FX_LOGS(ERROR) << "rooibok vmem " << window.name << " overlaps virt GIC/UART/PCI/mmio";
        return std::nullopt;
      }
      for (const auto& region : ram.regions) {
        if (Overlaps(window.base, window.size, region.base, region.size)) {
          FX_LOGS(ERROR) << "rooibok vmem " << window.name << " overlaps DRAM";
          return std::nullopt;
        }
      }
      for (const auto& other : ram.vmem) {
        if (Overlaps(window.base, window.size, other.base, other.size)) {
          FX_LOGS(ERROR) << "rooibok vmem " << window.name << " overlaps " << other.name;
          return std::nullopt;
        }
      }

      int irq_len = 0;
      const fdt32_t* irqs =
          static_cast<const fdt32_t*>(fdt_getprop(fdt, child, "interrupts", &irq_len));
      if (irqs && irq_len > 0) {
        const int cells = irq_len / static_cast<int>(sizeof(fdt32_t));
        if (cells < 1) {
          FX_LOGS(ERROR) << "rooibok vmem " << window.name << " invalid interrupts";
          return std::nullopt;
        }
        for (int i = 0; i < cells; ++i) {
          const uint32_t irq = fdt32_to_cpu(irqs[i]);
          if (irq >= kMaxSpi) {
            FX_LOGS(ERROR) << "rooibok vmem " << window.name << " irq " << irq << " >= 1024";
            return std::nullopt;
          }
          window.irqs.push_back(irq);
        }
      }
      ram.vmem.push_back(std::move(window));
    }
  }

  const int smmu = fdt_subnode_offset(fdt, node, "smmu");
  if (smmu >= 0) {
    if (!PropAddrSize(fdt, smmu, "reg", &ram.smmu_base, &ram.smmu_size) || ram.smmu_size == 0) {
      FX_LOGS(ERROR) << "rooibok smmu missing reg";
      return std::nullopt;
    }
    int sid_len = 0;
    const fdt32_t* sids =
        static_cast<const fdt32_t*>(fdt_getprop(fdt, smmu, "stream-ids", &sid_len));
    if (sids && sid_len > 0) {
      const int cells = sid_len / static_cast<int>(sizeof(fdt32_t));
      if (cells == 2 && fdt32_to_cpu(sids[1]) > 1 && fdt32_to_cpu(sids[1]) <= 0x2000) {
        const uint32_t base = fdt32_to_cpu(sids[0]);
        const uint32_t count = fdt32_to_cpu(sids[1]);
        ram.smmu_sids.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
          ram.smmu_sids.push_back(base + i);
        }
      } else {
        for (int i = 0; i < cells; ++i) {
          ram.smmu_sids.push_back(fdt32_to_cpu(sids[i]));
        }
      }
    }
  }

  return ram;
}

zx_status_t ParseHostDt() {
  if (g_cache.parsed) {
    return ZX_OK;
  }
  g_cache.parsed = true;

  fuchsia::boot::ItemsSyncPtr items;
  zx_status_t status = fdio_service_connect("/svc/fuchsia.boot.Items",
                                            items.NewRequest().TakeChannel().release());
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "connect fuchsia.boot.Items";
    return status;
  }

  zx::vmo vmo;
  uint32_t length = 0;
  status = items->Get(ZBI_TYPE_DEVICETREE, 0u, &vmo, &length);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "fuchsia.boot.Items Get ZBI_TYPE_DEVICETREE";
    return status;
  }
  if (!vmo || length == 0) {
    FX_LOGS(ERROR) << "no host DTB in ZBI";
    return ZX_ERR_NOT_FOUND;
  }

  const uint32_t page_size = zx_system_get_page_size();
  const size_t map_size = (static_cast<size_t>(length) + page_size - 1) & ~(page_size - 1);
  zx_vaddr_t mapped = 0;
  status = zx::vmar::root_self()->map(ZX_VM_PERM_READ, 0, vmo, 0, map_size, &mapped);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "map host DTB";
    return status;
  }

  const void* fdt = reinterpret_cast<const void*>(mapped);
  auto unmap = [mapped, map_size]() {
    zx::vmar::root_self()->unmap(mapped, map_size);
  };

  if (fdt_check_header(fdt) != 0) {
    FX_LOGS(ERROR) << "host DTB is not a valid FDT";
    unmap();
    return ZX_ERR_IO_DATA_INTEGRITY;
  }

  const int root = fdt_path_offset(fdt, "/rooibok");
  if (root < 0) {
    FX_LOGS(ERROR) << "host DTB has no /rooibok";
    unmap();
    return ZX_ERR_NOT_FOUND;
  }

  int node;
  fdt_for_each_subnode(node, fdt, root) {
    if (fdt_node_check_compatible(fdt, node, "rooibok,uos") == 0) {
      g_cache.uos = ParseGuest(fdt, node);
    } else if (fdt_node_check_compatible(fdt, node, "rooibok,aibox") == 0) {
      g_cache.aibox = ParseGuest(fdt, node);
    }
  }
  unmap();
  return ZX_OK;
}

}  // namespace

std::optional<GuestRam> GuestDram(GuestKind kind) {
  if (ParseHostDt() != ZX_OK) {
    return std::nullopt;
  }
  switch (kind) {
    case GuestKind::Uos:
      return g_cache.uos;
    case GuestKind::Aibox:
      return g_cache.aibox;
  }
  return std::nullopt;
}

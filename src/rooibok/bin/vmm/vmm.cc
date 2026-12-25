// Copyright 2022 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/bin/vmm/vmm.h"

#include <dirent.h>
#include <fuchsia/virtualization/cpp/fidl.h>
#include <inttypes.h>
#include <lib/async/cpp/task.h>
#include <lib/fdio/directory.h>
#include <lib/fdio/fd.h>
#include <lib/fdio/fdio.h>
#include <lib/fdio/namespace.h>
#include <lib/syslog/cpp/log_settings.h>
#include <lib/syslog/cpp/macros.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zircon/process.h>
#include <zircon/status.h>
#include <zircon/syscalls.h>
#include <zircon/syscalls/hypervisor.h>
#ifdef __ROOIBOK__
#include <lib/zx/bti.h>
#include <lib/zx/iommu.h>
#include <zircon/syscalls/iommu.h>
#endif

#include <atomic>
#include <unordered_map>
#include <vector>

#ifdef __ROOIBOK__
#include "src/rooibok/bin/rbk/bootloader.h"
#include "src/rooibok/bin/rbk/vcpu.h"
#include "src/rooibok/bin/rbk/vmid.h"
#endif
#include "src/rooibok/bin/vmm/linux.h"
#include "src/rooibok/bin/vmm/pci.h"
#include "src/rooibok/bin/vmm/platform_device.h"
#include "src/rooibok/bin/vmm/sysinfo.h"
#include "src/rooibok/bin/vmm/uart.h"
#include "src/rooibok/bin/vmm/zircon.h"

namespace vmm {

using ::fuchsia::virtualization::BalloonController;
using ::fuchsia::virtualization::GuestConfig;
using ::fuchsia::virtualization::GuestError;
using ::fuchsia::virtualization::HostVsockEndpoint;
using ::fuchsia::virtualization::KernelType;

namespace {

bool IsValidConfig(const ::fuchsia::virtualization::GuestConfig& guest_config) {
  if (!guest_config.has_guest_memory()) {
    FX_LOGS(ERROR) << "Config must set the amount of required guest memory";
    return false;
  }

  if (!guest_config.has_cpus()) {
    FX_LOGS(ERROR) << "Config must set the number of cpus";
    return false;
  }

  if (!guest_config.has_kernel_type()) {
    FX_LOGS(ERROR) << "Config must set a kernel type";
    return false;
  }

  switch (guest_config.kernel_type()) {
    case KernelType::ZIRCON:
    case KernelType::LINUX:
      break;
    default:
      FX_LOGS(ERROR) << "Unknown kernel: " << static_cast<int64_t>(guest_config.kernel_type());
      return false;
  }

  return true;
}

// Duplicates a socket, asserting on failure.
zx::socket DuplicateSocket(const zx::socket& socket) {
  zx::socket duplicate_socket;
  FX_CHECK(socket.duplicate(ZX_RIGHT_SAME_RIGHTS, &duplicate_socket) == ZX_OK);
  return duplicate_socket;
}

}  // namespace

Vmm::~Vmm() {
#ifdef __ROOIBOK__
  // Join VCPUs first so they cannot touch devices, but keep guest DRAM mapped
  // until mmio vsock/console have stopped walking virtqueue rings.
  if (guest_) {
    guest_->JoinVcpus();
  }
  mmio_vsock_.reset();
  mmio_console_.reset();
  vmlog_.reset();
#endif
  // Guest owns VCPU threads that may access other objects; join them first.
  guest_.reset();
#ifdef __ROOIBOK__
  if (vmlog_store_) {
    vmlog_store_->Shutdown();
  }
#endif
  if (outgoing_) {
    outgoing_->RemovePublicService<Guest>();
  }
}

fit::result<GuestError> Vmm::Initialize(GuestConfig cfg, ::sys::ComponentContext* context,
                                        async_dispatcher_t* dispatcher) {
#ifdef __ROOIBOK__
  if (cfg.has_cmdline() && GuestKindFromCmdline(cfg.cmdline()).has_value()) {
    if (!cfg.has_kernel_type()) {
      cfg.set_kernel_type(KernelType::LINUX);
    }
    if (!cfg.has_virtio_console()) {
      cfg.set_virtio_console(true);
    }
  }
#endif
  if (!IsValidConfig(cfg)) {
    return fit::error(GuestError::BAD_CONFIG);
  }

  outgoing_ = context->outgoing();

  DevMem dev_mem;
  guest_ = std::make_unique<::Guest>();
  uint64_t virtio_mem_region_size = 0;
  uint64_t virtio_mem_region_alignment = 0;
  if (cfg.has_virtio_mem() && cfg.virtio_mem()) {
    virtio_mem_region_size = cfg.virtio_mem_region_size();
    virtio_mem_region_alignment =
        std::max(cfg.virtio_mem_block_size(), cfg.virtio_mem_region_alignment());
  }
#ifdef __ROOIBOK__
  std::optional<GuestKind> rooibok_kind;
  std::optional<GuestRam> ram;
  if (cfg.has_cmdline()) {
    rooibok_kind = GuestKindFromCmdline(cfg.cmdline());
  }
  zx_status_t status;
  if (rooibok_kind.has_value()) {
    ram = GuestDram(*rooibok_kind);
    if (!ram.has_value()) {
      FX_LOGS(ERROR) << "host DTB /rooibok has no " << GuestKindName(*rooibok_kind) << " dram";
      return fit::error(GuestError::GUEST_INITIALIZATION_FAILURE);
    }
    std::vector<GuestMemoryRegion> regions;
    regions.reserve(ram->regions.size());
    for (const auto& r : ram->regions) {
      FX_LOGS(INFO) << "Rooibok guest=" << GuestKindName(*rooibok_kind) << " reserved DRAM 0x"
                    << std::hex << r.base << "+0x" << r.size;
      regions.push_back({.base = r.base, .size = r.size});
    }
    FX_LOGS(INFO) << "InitResvGuestDram begin";
    status = guest_->InitResvGuestDram(regions);
    FX_LOGS(INFO) << "InitResvGuestDram done status=" << status;
    if (status != ZX_OK) {
      return fit::error(GuestError::GUEST_INITIALIZATION_FAILURE);
    }
    if (ram->vcpu_count == 0 || ram->vcpu_count > ::Guest::kMaxVcpus) {
      FX_LOGS(ERROR) << "host DTB vcpu=" << ram->vcpu_count << " invalid";
      return fit::error(GuestError::GUEST_INITIALIZATION_FAILURE);
    }
    cfg.set_cpus(static_cast<uint8_t>(ram->vcpu_count));
    if (ram->sched_policy == kSchedPolicyYield) {
      rooibok::SetCpuBind(ram->pcpu);
    }
    status = rooibok::MapVmem(guest_.get(), ram->vmem);
    if (status != ZX_OK) {
      return fit::error(GuestError::GUEST_INITIALIZATION_FAILURE);
    }
  } else {
    status =
        guest_->Init(cfg.guest_memory(), virtio_mem_region_size, virtio_mem_region_alignment);
  }
#else
  zx_status_t status =
      guest_->Init(cfg.guest_memory(), virtio_mem_region_size, virtio_mem_region_alignment);
#endif
  if (status != ZX_OK) {
    return fit::error(GuestError::GUEST_INITIALIZATION_FAILURE);
  }

  // Setup interrupt controller.
  interrupt_controller_ = std::make_unique<InterruptController>(guest_.get());
#if __aarch64__
#ifdef __ROOIBOK__
  if (ram.has_value()) {
    FX_LOGS(INFO) << "GIC Init cpus=" << static_cast<int>(cfg.cpus()) << " gicd=0x" << std::hex
                  << kRooibokGicdPhysBase << " gicr=0x" << kRooibokGicrPhysBase;
    status = interrupt_controller_->Init(cfg.cpus(), kRooibokGicdPhysBase, kRooibokGicrPhysBase);
  } else {
    FX_LOGS(INFO) << "GIC Init cpus=" << static_cast<int>(cfg.cpus());
    status = interrupt_controller_->Init(cfg.cpus());
  }
#else
  FX_LOGS(INFO) << "GIC Init cpus=" << static_cast<int>(cfg.cpus());
  status = interrupt_controller_->Init(cfg.cpus());
#endif
#elif __x86_64__
  status = interrupt_controller_->Init();
#else
#error Unknown architecture.
#endif
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to create interrupt controller";
    return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
  }
#ifdef __ROOIBOK__
#if __aarch64__
  guest_->set_interrupt_controller(interrupt_controller_.get());
#endif
#endif
#ifdef __ROOIBOK__
#if __aarch64__
  if (ram.has_value()) {
    status = interrupt_controller_->PassThroughInterrupts(rooibok::VmemIrqs(ram->vmem));
    if (status != ZX_OK) {
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
    if (ram->smmu_base != 0 && ram->smmu_size != 0) {
      zx::resource iommu_resource;
      status = get_iommu_resource(&iommu_resource);
      if (status != ZX_OK) {
        FX_PLOGS(ERROR, status) << "Failed to get IOMMU resource";
        return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
      }
      zx_iommu_desc_smmuv3_t desc = {.mmio_phys = ram->smmu_base, .mmio_size = ram->smmu_size};
      status = zx::iommu::create(iommu_resource, ZX_IOMMU_TYPE_ARM_SMMUV3, &desc, sizeof(desc),
                                 &smmu_);
      if (status != ZX_OK) {
        FX_PLOGS(ERROR, status) << "SMMU create 0x" << std::hex << ram->smmu_base;
        return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
      }
      status = zx::bti::create(smmu_, ZX_BTI_SET_GUEST, guest_->object().get(), &smmu_guest_);
      if (status != ZX_OK) {
        FX_PLOGS(ERROR, status) << "SMMU set_guest";
        return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
      }
      for (uint32_t sid : ram->smmu_sids) {
        zx::bti bti;
        status = zx::bti::create(smmu_, 0, sid, &bti);
        if (status != ZX_OK) {
          FX_PLOGS(ERROR, status) << "SMMU attach sid 0x" << std::hex << sid;
          return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
        }
        smmu_btis_.push_back(std::move(bti));
      }
      if (!ram->smmu_sids.empty()) {
        FX_LOGS(INFO) << "SMMU attach 0x" << std::hex << ram->smmu_sids.front() << "+0x"
                      << ram->smmu_sids.size();
      }
    }
  }
#endif
#endif
  platform_devices_.push_back(interrupt_controller_.get());

  // Setup UARTs.
  zx::socket host_serial_socket;
  FX_CHECK(zx::socket::create(0, &host_serial_socket, &client_serial_socket_) == ZX_OK);
  uart_ = std::make_unique<Uart>(std::move(host_serial_socket));
#if __aarch64__
#ifdef __ROOIBOK__
  if (rooibok_kind.has_value()) {
    FX_LOGS(INFO) << "UART Init 0x" << std::hex << kRooibokPl011PhysBase;
    status = uart_->Init(guest_.get(), kRooibokPl011PhysBase);
    if (status == ZX_OK) {
      FX_LOGS(INFO) << "UART mapped 0x" << std::hex << kRooibokPl011PhysBase;
    }
  } else {
    status = uart_->Init(guest_.get());
  }
#else
  status = uart_->Init(guest_.get());
#endif
#elif __x86_64__
  status =
      uart_->Init(guest_.get(), [this](uint32_t irq) { interrupt_controller_->Interrupt(irq); });
#else
#error Unknown architecture.
#endif
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to create UART";
    return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
  }
#ifdef __ROOIBOK__
#if __aarch64__
  if (rooibok_kind.has_value()) {
    vmlog_store_ = std::make_unique<VmlogStore>();
    vmlog_store_->Initialize(*rooibok_kind);
    uart_->SetVmlogStore(vmlog_store_.get());
  }
#endif
#endif
  platform_devices_.push_back(uart_.get());

#if __aarch64__
#ifdef __ROOIBOK__
  if (!rooibok_kind.has_value()) {
#endif
  // Setup PL031 RTC.
  pl031_ = std::make_unique<Pl031>();
  status = pl031_->Init(guest_.get());
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to create PL031 RTC";
    return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
  }
  platform_devices_.push_back(pl031_.get());
#ifdef __ROOIBOK__
  } else {
    FX_LOGS(INFO) << "skip PL031";
  }
#endif
#elif __x86_64__
  // Setup IO ports.
  io_port_ = std::make_unique<IoPort>();
  status = io_port_->Init(guest_.get());
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to create IO ports";
    return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
  }
#else
#error Unknown architecture.
#endif

  // Setup PCI.
#ifdef __ROOIBOK__
  if (rooibok_kind.has_value()) {
    FX_LOGS(INFO) << "skip PCI ECAM (virtio-mmio console)";
  } else {
#endif
  pci_bus_ = std::make_unique<PciBus>(guest_.get(), interrupt_controller_.get());
  FX_LOGS(INFO) << "PCI Init";
  status = pci_bus_->Init(dispatcher);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to create PCI bus";
    return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
  }
  platform_devices_.push_back(pci_bus_.get());
#ifdef __ROOIBOK__
  }
  if (rooibok_kind.has_value()) {
    if ((cfg.has_virtio_mem() && cfg.virtio_mem()) ||
        (cfg.has_virtio_balloon() && cfg.virtio_balloon()) ||
        (cfg.has_virtio_rng() && cfg.virtio_rng()) ||
        (cfg.has_virtio_sound() && cfg.virtio_sound()) ||
        (cfg.has_block_devices() && !cfg.block_devices().empty())) {
      FX_LOGS(ERROR) << "rooibok guests use virtio-mmio console and vsock only";
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
  }
#endif

  // Setup mem device.
  if (cfg.has_virtio_mem() && cfg.virtio_mem()) {
    mem_ = std::make_unique<VirtioMem>(guest_->phys_mem(), cfg.virtio_mem_block_size(),
                                       guest_->mem_pluggable_region_addr(),
                                       cfg.virtio_mem_region_size());
    status = pci_bus_->Connect(mem_->pci_device(), dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to connect mem device";
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
    status = mem_->Start(guest_->object(), context, dispatcher, cfg.virtio_mem_block_size(),
                         cfg.virtio_mem_region_size());
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to start mem device";
      return fit::error(GuestError::DEVICE_START_FAILURE);
    }
  }
  // Setup balloon device.
  if (cfg.has_virtio_balloon() && cfg.virtio_balloon()) {
    balloon_ = std::make_unique<VirtioBalloon>(guest_->phys_mem());
    status = pci_bus_->Connect(balloon_->pci_device(), dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to connect balloon device";
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
    status = balloon_->Start(guest_->object(), context, dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to start balloon device";
      return fit::error(GuestError::DEVICE_START_FAILURE);
    }
  }

  // Create a new VirtioBlock device for each device requested.
  for (auto& block_device : *cfg.mutable_block_devices()) {
    auto block = std::make_unique<VirtioBlock>(guest_->phys_mem(), block_device.mode,
                                               std::move(block_device.format));
    status = pci_bus_->Connect(block->pci_device(), dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to connect block device";
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
    status =
        block->Start(guest_->object(), block_device.id, context, dispatcher, block_devices_.size());

    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to start block device";
      return fit::error(GuestError::DEVICE_START_FAILURE);
    }
    block_devices_.push_back(std::move(block));
  }

  // Setup console device.
  if (cfg.has_virtio_console() && cfg.virtio_console()) {
    zx::socket host_console_socket;
    FX_CHECK(zx::socket::create(0, &host_console_socket, &client_console_socket_) == ZX_OK);
#ifdef __ROOIBOK__
    if (rooibok_kind.has_value()) {
      FX_LOGS(INFO) << "virtio-mmio console Init";
      mmio_console_ = std::make_unique<VirtioMmioConsole>(guest_->phys_mem(),
                                                          interrupt_controller_.get());
      status = mmio_console_->Init(guest_.get(), std::move(host_console_socket), dispatcher);
      if (status != ZX_OK) {
        FX_PLOGS(ERROR, status) << "Failed to start virtio-mmio console";
        return fit::error(GuestError::DEVICE_START_FAILURE);
      }
    } else {
#endif
    FX_LOGS(INFO) << "virtio-console Init";
    console_ = std::make_unique<VirtioConsole>(guest_->phys_mem());
    status = pci_bus_->Connect(console_->pci_device(), dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to connect console device";
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
    status = console_->Start(guest_->object(), std::move(host_console_socket), context, dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to start console device";
      return fit::error(GuestError::DEVICE_START_FAILURE);
    }
#ifdef __ROOIBOK__
    }
#endif
  }

  if (cfg.has_virtio_gpu() && cfg.virtio_gpu()) {
    FX_LOGS(ERROR) << "virtio-gpu was removed from this tree";
    return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
  }

  // Setup RNG device.
  if (cfg.has_virtio_rng() && cfg.virtio_rng()) {
    rng_ = std::make_unique<VirtioRng>(guest_->phys_mem());
    status = pci_bus_->Connect(rng_->pci_device(), dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to connect RNG device";
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
    status = rng_->Start(guest_->object(), context, dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to start RNG device";
      return fit::error(GuestError::DEVICE_START_FAILURE);
    }
  }

  if (cfg.has_virtio_vsock() && cfg.virtio_vsock()) {
#ifdef __ROOIBOK__
    if (rooibok_kind.has_value()) {
      FX_LOGS(INFO) << "virtio-mmio vsock Init cid " << GuestCid(*rooibok_kind);
      mmio_vsock_ = std::make_unique<VirtioMmioVsock>(guest_->phys_mem(),
                                                      interrupt_controller_.get(),
                                                      GuestCid(*rooibok_kind));
      fuchsia::rooibok::ivc::HubPtr hub;
      context->svc()->Connect(hub.NewRequest());
      status = mmio_vsock_->Init(guest_.get(), std::move(hub), dispatcher);
      if (status != ZX_OK) {
        FX_PLOGS(ERROR, status) << "Failed to start virtio-mmio vsock";
        return fit::error(GuestError::DEVICE_START_FAILURE);
      }
      if (cfg.has_vsock_listeners()) {
        for (auto& listener : *cfg.mutable_vsock_listeners()) {
          mmio_vsock_->Listen(listener.port, std::move(listener.acceptor), [](auto) {});
        }
      }
    } else {
#endif
    vsock_ = std::make_unique<controller::VirtioVsock>(guest_->phys_mem());
    status = pci_bus_->Connect(vsock_->pci_device(), dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to connect vsock device";
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
    status = vsock_->Start(guest_->object(), std::move(*cfg.mutable_vsock_listeners()), context,
                           dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to start vsock device";
      return fit::error(GuestError::DEVICE_START_FAILURE);
    }
#ifdef __ROOIBOK__
    }
#endif
  }

  // Setup sound device.
  if (cfg.has_virtio_sound() && cfg.virtio_sound()) {
    sound_ = std::make_unique<VirtioSound>(guest_->phys_mem());
    status = pci_bus_->Connect(sound_->pci_device(), dispatcher);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to connect sound device";
      return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
    }
    status = sound_->Start(guest_->object(), context, dispatcher,
                           cfg.has_virtio_sound_input() && cfg.virtio_sound_input());
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to start sound device";
      return fit::error(GuestError::DEVICE_START_FAILURE);
    }
  }

#ifdef __ROOIBOK__
  // FIT load uses the host DRAM mapping, including the last 1 MiB that
  // Vmlog::Initialize unmaps. Load first.
  if (rooibok_kind.has_value()) {
    status = setup_bootloader(&cfg, guest_->phys_mem(), dev_mem, guest_->memory_regions(),
                              platform_devices_, &entry_, &boot_ptr_);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "Failed to load kernel";
      return fit::error(GuestError::KERNEL_LOAD_FAILURE);
    }
    FX_LOGS(INFO) << "FIT ready guest_ip=0x" << std::hex << entry_ << " dtb=0x" << boot_ptr_;
  }
  if (cfg.has_cmdline()) {
    if (auto kind = GuestKindFromCmdline(cfg.cmdline()); kind.has_value()) {
      FX_LOGS(INFO) << "create Vmlog BE";
      vmlog_ = std::make_unique<Vmlog>(*kind, vmlog_store_.get());
      status = vmlog_->Initialize(guest_.get());
      if (status != ZX_OK) {
        FX_PLOGS(ERROR, status) << "Failed to initialize vmlog";
        return fit::error(GuestError::DEVICE_INITIALIZATION_FAILURE);
      }
      status = vmlog_->Start();
      if (status != ZX_OK) {
        FX_PLOGS(ERROR, status) << "Failed to start vmlog";
        return fit::error(GuestError::DEVICE_START_FAILURE);
      }
      guest_->set_vmlog_notify([this]() {
        if (vmlog_) {
          vmlog_->Notify();
        }
      });
      platform_devices_.push_back(vmlog_.get());
    }
  }
#endif

#if __x86_64__
  if (auto result = CreatePageTable(guest_->phys_mem()); result.is_error()) {
    FX_PLOGS(ERROR, result.status_value()) << "Failed to create page table";
    return fit::error(GuestError::INTERNAL_ERROR);
  }

  const AcpiConfig acpi_cfg = {
      .dsdt_path = kDsdtPath,
      .mcfg_path = kMcfgPath,
      .io_apic_addr = IoApic::kPhysBase,
      .cpus = cfg.cpus(),
  };
  status = create_acpi_table(acpi_cfg, guest_->phys_mem());
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to create ACPI table";
    return fit::error(GuestError::INTERNAL_ERROR);
  }
#endif  // __x86_64__

  // Add any trap ranges as device memory.
  for (const IoMapping& mapping : guest_->mappings()) {
    if ((mapping.kind() == ZX_GUEST_TRAP_MEM || mapping.kind() == ZX_GUEST_TRAP_BELL) &&
        !dev_mem.AddRange(mapping.base(), mapping.size())) {
      FX_LOGS(ERROR) << "Failed to add trap range as device memory";
      return fit::error(GuestError::INTERNAL_ERROR);
    }
  }

  // Device memory has been finalized. Ensure that there's no overlap with the generated guest
  // memory ranges.
  dev_mem.Finalize();
  if (dev_mem.HasGuestMemoryOverlap(guest_->memory_regions())) {
    // Logs faulty guest ranges internally.
    return fit::error(GuestError::DEVICE_MEMORY_OVERLAP);
  }

  // Setup kernel.
  switch (cfg.kernel_type()) {
    case fuchsia::virtualization::KernelType::ZIRCON:
      status = setup_zircon(&cfg, guest_->phys_mem(), dev_mem, guest_->memory_regions(),
                            platform_devices_, &entry_, &boot_ptr_);
      break;
    case fuchsia::virtualization::KernelType::LINUX:
#ifdef __ROOIBOK__
      if (rooibok_kind.has_value()) {
        break;
      }
#endif
      status = setup_linux(&cfg, guest_->phys_mem(), dev_mem, guest_->memory_regions(),
                           platform_devices_, &entry_, &boot_ptr_);
      break;
  }
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to load kernel";
    return fit::error(GuestError::KERNEL_LOAD_FAILURE);
  }

  auto result = AddPublicServices();
  if (result.is_error()) {
    return result;
  }

  return fit::ok();
}

fit::result<GuestError> Vmm::StartPrimaryVcpu(
    fit::function<void(fit::result<GuestError>)> stop_callback) {
  guest_->set_stop_callback(std::move(stop_callback));
#ifdef __ROOIBOK__
  FX_LOGS(INFO) << "Start VCPU-0 ip=0x" << std::hex << entry_ << " x0=0x" << boot_ptr_;
#endif
  zx_status_t status = guest_->StartVcpu(/*id=*/0, entry_, boot_ptr_);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to start VCPU-0";
    return fit::error(GuestError::VCPU_START_FAILURE);
  }

  return fit::ok();
}

zx_gpaddr_t Vmm::AllocDeviceAddr(size_t device_size) {
  const zx_gpaddr_t ret = next_device_address_;
  next_device_address_ += device_size;
  return ret;
}

fit::result<GuestError> Vmm::AddPublicServices() {
  zx_status_t status = outgoing_->AddPublicService(guest_bindings_.GetHandler(this));
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "Failed to add guest controller public service";
    return fit::error(GuestError::DUPLICATE_PUBLIC_SERVICES);
  }
  return fit::ok();
}

void Vmm::GetSerial(GetSerialCallback callback) {
  FX_CHECK(client_serial_socket_.is_valid());
  callback(DuplicateSocket(client_serial_socket_));
}

void Vmm::GetConsole(GetConsoleCallback callback) {
#ifdef __ROOIBOK__
  if (mmio_console_) {
    callback(fpromise::ok(DuplicateSocket(client_console_socket_)));
    return;
  }
#endif
  if (console_) {
    FX_CHECK(client_serial_socket_.is_valid());
    callback(fpromise::ok(DuplicateSocket(client_console_socket_)));
  } else {
    FX_LOGS(WARNING) << "Attempted to get console socket, but the console device is not present";
    callback(fpromise::error(GuestError::DEVICE_NOT_PRESENT));
  }
}

void Vmm::GetHostVsockEndpoint(fidl::InterfaceRequest<HostVsockEndpoint> endpoint,
                               GetHostVsockEndpointCallback callback) {
#ifdef __ROOIBOK__
  if (mmio_vsock_) {
    mmio_vsock_->GetHostVsockEndpoint(std::move(endpoint));
    callback(fpromise::ok());
    return;
  }
#endif
  if (vsock_) {
    vsock_->GetHostVsockEndpoint(std::move(endpoint));
    callback(fpromise::ok());
  } else {
    FX_LOGS(WARNING) << "Attempted to get HostVsockEndpoint, but the vsock device is not present";
    callback(fpromise::error(GuestError::DEVICE_NOT_PRESENT));
  }
}

void Vmm::GetBalloonController(fidl::InterfaceRequest<BalloonController> endpoint,
                               GetBalloonControllerCallback callback) {
  if (balloon_) {
    balloon_->ConnectToBalloonController(std::move(endpoint));
    callback(fpromise::ok());
  } else {
    FX_LOGS(WARNING) << "Attempted to get BalloonController, but the balloon device is not present";
    callback(fpromise::error(GuestError::DEVICE_NOT_PRESENT));
  }
}

void Vmm::GetMemController(fidl::InterfaceRequest<fuchsia::virtualization::MemController> endpoint,
                           GetMemControllerCallback callback) {
  if (mem_) {
    mem_->ConnectToMemController(std::move(endpoint));
    callback(fpromise::ok());
  } else {
    FX_LOGS(WARNING) << "Attempted to get MemController, but the mem device is not present";
    callback(fpromise::error(GuestError::DEVICE_NOT_PRESENT));
  }
}

void Vmm::NotifyClientsShutdown(zx_status_t status) { guest_bindings_.CloseAll(status); }

}  // namespace vmm

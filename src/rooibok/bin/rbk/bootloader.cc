// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "src/rooibok/bin/rbk/bootloader.h"

#include <dirent.h>
#include <fidl/fuchsia.hardware.block.volume/cpp/wire.h>
#include <lib/component/incoming/cpp/protocol.h>
#include <lib/syslog/cpp/macros.h>
#include <lib/zx/vmar.h>
#include <string.h>
#include <zircon/syscalls.h>

#include <algorithm>
#include <vector>

#include <fuchsia/hardware/block/driver/c/banjo.h>

#include "src/storage/lib/block_client/cpp/remote_block_device.h"
#include "src/rooibok/bin/rbk/vmid.h"

__BEGIN_CDECLS
#include <libfdt.h>
__END_CDECLS

namespace {

constexpr char kBlockDir[] = "/block";
constexpr char kVolume[] = "fuchsia.hardware.block.volume.Volume";
constexpr uint32_t kArm64ImageMagic = 0x644d5241;  // ARM\x64
constexpr uint32_t kFitLoadAny = 0xffffff00;
constexpr uint32_t kFitLoadHigh = 0xffffff01;
constexpr size_t kFitHdrMax = 0x10000;
// SDHCI cache-ops physical VMOs with ZX_ERR_NOT_SUPPORTED. Bounce through a
// paged VMO (kSdmmcPagesCount = 512 → 2 MiB). Block core splits FIFO reads.
constexpr size_t kBounce = 0x200000;

std::string TrimPartitionName(std::string_view raw) {
  while (!raw.empty() && (raw.back() == '\0' || raw.back() == ' ')) {
    raw.remove_suffix(1);
  }
  return std::string(raw);
}

std::string PartitionLabel(
    const fidl::WireResult<fuchsia_hardware_block_volume::Volume::GetName>& result) {
  if (!result.ok() || result.value().status != ZX_OK || result.value().name.is_null()) {
    return {};
  }
  return TrimPartitionName({result.value().name.data(), result.value().name.size()});
}

zx_status_t open_named_partition(
    const char* part_name, fidl::ClientEnd<fuchsia_hardware_block_volume::Volume>* out) {
  std::string path = std::string(kBlockDir) + "/" + part_name + "/" + kVolume;
  zx::result client = component::Connect<fuchsia_hardware_block_volume::Volume>(path.c_str());
  if (client.is_ok()) {
    *out = std::move(client.value());
    return ZX_OK;
  }

  DIR* dir = opendir(kBlockDir);
  if (!dir) {
    FX_LOGS(ERROR) << "open " << kBlockDir << ": " << strerror(errno);
    return ZX_ERR_NOT_FOUND;
  }
  zx_status_t found = ZX_ERR_NOT_FOUND;
  while (dirent* de = readdir(dir)) {
    if (de->d_name[0] == '.') {
      continue;
    }
    path = std::string(kBlockDir) + "/" + de->d_name + "/" + kVolume;
    client = component::Connect<fuchsia_hardware_block_volume::Volume>(path.c_str());
    if (client.is_error()) {
      continue;
    }
    const fidl::WireResult result = fidl::WireCall(client.value())->GetName();
    if (PartitionLabel(result) != part_name) {
      continue;
    }
    *out = std::move(client.value());
    found = ZX_OK;
    break;
  }
  closedir(dir);
  return found;
}

bool InRam(const GuestRam& ram, uint64_t pa, uint64_t size) {
  if (size == 0) {
    return false;
  }
  const uint64_t end = pa + size;
  if (end < pa) {
    return false;
  }
  for (const GuestRamRegion& region : ram.regions) {
    if (pa >= region.base && end <= region.base + region.size) {
      return true;
    }
  }
  return false;
}

zx_status_t fifo_read(block_client::RemoteBlockDevice& device, vmoid_t vmoid, uint64_t vmo_off,
                      uint64_t dev_off, uint32_t blocks) {
  if (blocks == 0) {
    return ZX_OK;
  }
  block_fifo_request_t req = {};
  req.command.opcode = BLOCK_OPCODE_READ;
  req.vmoid = vmoid;
  req.length = blocks;
  req.vmo_offset = vmo_off;
  req.dev_offset = dev_off;
  zx_status_t status = device.FifoTransaction(&req, 1);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "block FIFO read " << blocks << " blocks";
  }
  return status;
}

struct BounceDma {
  block_client::RemoteBlockDevice* device = nullptr;
  zx::vmo vmo;
  zx_vaddr_t mapped = 0;
  storage::Vmoid vmoid;

  ~BounceDma() {
    if (device && vmoid.IsAttached()) {
      device->BlockDetachVmo(std::move(vmoid));
    }
    if (mapped != 0) {
      zx::vmar::root_self()->unmap(mapped, kBounce);
    }
  }

  zx_status_t Init(block_client::RemoteBlockDevice* dev) {
    device = dev;
    zx_status_t status = zx::vmo::create(kBounce, 0, &vmo);
    if (status != ZX_OK) {
      return status;
    }
    status = zx::vmar::root_self()->map(ZX_VM_PERM_READ | ZX_VM_PERM_WRITE, 0, vmo, 0, kBounce,
                                        &mapped);
    if (status != ZX_OK) {
      return status;
    }
    status = device->BlockAttachVmo(vmo, &vmoid);
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "block AttachVmo bounce";
    }
    return status;
  }
};

zx_status_t dma_blob(BounceDma& dma, uint32_t block_size, const PhysMem& phys_mem,
                     const GuestRam& ram, uint64_t dest, uint64_t dest_max, uint64_t src_off,
                     uint32_t size, const char* name) {
  if (size == 0 || size > dest_max || !InRam(ram, dest, size)) {
    FX_LOGS(ERROR) << name << " size " << size << " dest 0x" << std::hex << dest << " (max "
                   << dest_max << ")";
    return ZX_ERR_OUT_OF_RANGE;
  }
  if (block_size == 0 || kBounce % block_size != 0) {
    return ZX_ERR_INVALID_ARGS;
  }

  const uint8_t* bounce = reinterpret_cast<const uint8_t*>(dma.mapped);
  uint64_t done = 0;
  while (done < size) {
    const uint64_t file_off = src_off + done;
    const uint64_t skip = file_off % block_size;
    const uint64_t aligned = file_off - skip;
    const uint64_t n = std::min(size - done, kBounce - skip);
    const uint64_t read_blocks = (skip + n + block_size - 1) / block_size;
    zx_status_t status =
        fifo_read(*dma.device, dma.vmoid.get(), 0, aligned / block_size,
                  static_cast<uint32_t>(read_blocks));
    if (status != ZX_OK) {
      FX_PLOGS(ERROR, status) << "DMA " << name << " from GPT +" << file_off;
      return status;
    }
    // Dest sits inside a DRAM bank, not on a hole edge. memcpy is fine.
    memcpy(phys_mem.ptr(dest + done, n), bounce + skip, n);
    done += n;
  }
  FX_LOGS(INFO) << "Loaded " << name << " (" << (size / 1024) << " KiB) at 0x" << std::hex << dest;
  return ZX_OK;
}

zx_status_t read_fit_header(block_client::RemoteBlockDevice& device, uint32_t block_size,
                            uint64_t part_size, std::vector<uint8_t>* out) {
  if (block_size == 0 || kFitHdrMax % block_size != 0) {
    return ZX_ERR_INVALID_ARGS;
  }
  const uint64_t hdr_bytes = std::min<uint64_t>(kFitHdrMax, part_size);
  if (hdr_bytes < sizeof(struct fdt_header) || hdr_bytes % block_size != 0) {
    return ZX_ERR_IO_DATA_INTEGRITY;
  }
  zx::vmo vmo;
  zx_status_t status = zx::vmo::create(hdr_bytes, 0, &vmo);
  if (status != ZX_OK) {
    return status;
  }
  storage::Vmoid vmoid;
  status = device.BlockAttachVmo(vmo, &vmoid);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "FIT header AttachVmo";
    return status;
  }
  status = fifo_read(device, vmoid.get(), 0, 0, static_cast<uint32_t>(hdr_bytes / block_size));
  zx_status_t detach = device.BlockDetachVmo(std::move(vmoid));
  if (status != ZX_OK) {
    return status;
  }
  if (detach != ZX_OK) {
    return detach;
  }
  out->resize(hdr_bytes);
  status = vmo.read(out->data(), 0, hdr_bytes);
  if (status != ZX_OK) {
    return status;
  }
  if (fdt_check_header(out->data()) != 0) {
    FX_LOGS(ERROR) << "GPT slot is not a FIT";
    return ZX_ERR_IO_DATA_INTEGRITY;
  }
  const size_t fdt_len = fdt_totalsize(out->data());
  if (fdt_len < sizeof(struct fdt_header) || fdt_len > hdr_bytes) {
    FX_LOGS(ERROR) << "FIT FDT " << fdt_len << " does not fit " << hdr_bytes << " byte header";
    return ZX_ERR_IO_DATA_INTEGRITY;
  }
  out->resize(fdt_len);
  return ZX_OK;
}

zx_status_t fit_u32(const void* fit, int node, const char* name, uint32_t* out) {
  int len = 0;
  const fdt32_t* p = static_cast<const fdt32_t*>(fdt_getprop(fit, node, name, &len));
  if (!p || len < static_cast<int>(sizeof(fdt32_t))) {
    return ZX_ERR_NOT_FOUND;
  }
  *out = fdt32_to_cpu(*p);
  return ZX_OK;
}

zx_status_t fit_addr(const void* fit, int node, const char* name, uint64_t* out) {
  int len = 0;
  const fdt32_t* p = static_cast<const fdt32_t*>(fdt_getprop(fit, node, name, &len));
  if (!p || len < static_cast<int>(sizeof(fdt32_t))) {
    return ZX_ERR_NOT_FOUND;
  }
  if (fdt_address_cells(fit, 0) == 2 && len >= static_cast<int>(2 * sizeof(fdt32_t))) {
    *out = (static_cast<uint64_t>(fdt32_to_cpu(p[0])) << 32) | fdt32_to_cpu(p[1]);
    return ZX_OK;
  }
  *out = fdt32_to_cpu(p[0]);
  return ZX_OK;
}

struct FitBlob {
  const void* embedded = nullptr;
  uint32_t pos = 0;
  uint32_t size = 0;
  uint64_t load = 0;
  bool external = false;
};

zx_status_t fit_image_blob(const void* fit, size_t fdt_len, size_t img_len, int node,
                           FitBlob* out) {
  int len = 0;
  const void* data = fdt_getprop(fit, node, "data", &len);
  *out = {};
  if (data && len > 0) {
    out->embedded = data;
    out->size = static_cast<uint32_t>(len);
    (void)fit_addr(fit, node, "load", &out->load);
    return ZX_OK;
  }
  uint32_t size = 0;
  if (fit_u32(fit, node, "data-size", &size) != ZX_OK || size == 0) {
    return ZX_ERR_NOT_FOUND;
  }
  uint32_t pos = 0;
  if (fit_u32(fit, node, "data-position", &pos) != ZX_OK) {
    uint32_t off = 0;
    if (fit_u32(fit, node, "data-offset", &off) != ZX_OK) {
      return ZX_ERR_NOT_FOUND;
    }
    pos = static_cast<uint32_t>((fdt_len + 3u) & ~3u) + off;
  }
  if (static_cast<uint64_t>(pos) + size > img_len) {
    return ZX_ERR_OUT_OF_RANGE;
  }
  out->pos = pos;
  out->size = size;
  out->external = true;
  (void)fit_addr(fit, node, "load", &out->load);
  return ZX_OK;
}

int fit_image_node(const void* fit, const char* name) {
  const int images = fdt_path_offset(fit, "/images");
  return images < 0 ? images : fdt_subnode_offset(fit, images, name);
}

zx_status_t conf_images(const void* fit, const char** kernel, const char** fdt,
                        const char** ramdisk) {
  *kernel = nullptr;
  *fdt = nullptr;
  *ramdisk = nullptr;
  const int confs = fdt_path_offset(fit, "/configurations");
  if (confs < 0) {
    return ZX_ERR_NOT_FOUND;
  }
  int len = 0;
  const char* def = static_cast<const char*>(fdt_getprop(fit, confs, "default", &len));
  if (!def) {
    return ZX_ERR_NOT_FOUND;
  }
  const int conf = fdt_subnode_offset(fit, confs, def);
  if (conf < 0) {
    return ZX_ERR_NOT_FOUND;
  }
  *kernel = static_cast<const char*>(fdt_getprop(fit, conf, "kernel", &len));
  *fdt = static_cast<const char*>(fdt_getprop(fit, conf, "fdt", &len));
  *ramdisk = static_cast<const char*>(fdt_getprop(fit, conf, "ramdisk", &len));
  return (*kernel && *fdt) ? ZX_OK : ZX_ERR_NOT_FOUND;
}

uint64_t payload_pa(uint64_t load, uint64_t fallback) {
  if (load == 0 || load == kFitLoadAny || load == kFitLoadHigh) {
    return fallback;
  }
  return load;
}

zx_status_t place_blob(BounceDma& dma, uint32_t block_size, const PhysMem& phys_mem,
                       const GuestRam& ram, const FitBlob& blob, uint64_t dest, size_t dest_max,
                       const char* name) {
  if (blob.external) {
    return dma_blob(dma, block_size, phys_mem, ram, dest, dest_max, blob.pos, blob.size, name);
  }
  if (blob.size == 0 || blob.size > dest_max || !InRam(ram, dest, blob.size) || !blob.embedded) {
    FX_LOGS(ERROR) << name << " size " << blob.size << " dest 0x" << std::hex << dest;
    return ZX_ERR_OUT_OF_RANGE;
  }
  phys_mem.copy(dest, blob.embedded, blob.size);
  return ZX_OK;
}

zx_status_t unpack_fit(BounceDma& dma, uint32_t block_size, uint64_t part_size,
                       const PhysMem& phys_mem, const GuestRam& ram, const void* fit,
                       size_t fdt_len, uintptr_t* guest_ip, uintptr_t* boot_ptr) {
  const char* kernel_name = nullptr;
  const char* fdt_name = nullptr;
  const char* ramdisk_name = nullptr;
  if (conf_images(fit, &kernel_name, &fdt_name, &ramdisk_name) != ZX_OK) {
    FX_LOGS(ERROR) << "FIT needs default conf with kernel and fdt";
    return ZX_ERR_NOT_FOUND;
  }

  FitBlob kernel_blob;
  FitBlob fdt_blob;
  FitBlob ramdisk_blob;
  int node = fit_image_node(fit, kernel_name);
  if (node < 0 || fit_image_blob(fit, fdt_len, part_size, node, &kernel_blob) != ZX_OK) {
    FX_LOGS(ERROR) << "FIT kernel not found";
    return ZX_ERR_NOT_FOUND;
  }
  node = fit_image_node(fit, fdt_name);
  if (node < 0 || fit_image_blob(fit, fdt_len, part_size, node, &fdt_blob) != ZX_OK) {
    FX_LOGS(ERROR) << "FIT fdt not found";
    return ZX_ERR_NOT_FOUND;
  }
  if (ramdisk_name) {
    node = fit_image_node(fit, ramdisk_name);
    if (node < 0 || fit_image_blob(fit, fdt_len, part_size, node, &ramdisk_blob) != ZX_OK) {
      FX_LOGS(ERROR) << "FIT ramdisk not found";
      return ZX_ERR_NOT_FOUND;
    }
  }

  const uint64_t kernel_pa = payload_pa(kernel_blob.load, ram.kernel);
  zx_status_t status = place_blob(dma, block_size, phys_mem, ram, kernel_blob, kernel_pa,
                                  ram.kernel_max, "kernel");
  if (status != ZX_OK) {
    return status;
  }
  uint32_t magic = 0;
  if (kernel_blob.size >= 0x40) {
    memcpy(&magic, static_cast<uint8_t*>(phys_mem.ptr(kernel_pa, kernel_blob.size)) + 0x38,
           sizeof(magic));
  }
  if (magic != kArm64ImageMagic) {
    FX_LOGS(ERROR) << "kernel is not an ARM64 Linux Image";
    return ZX_ERR_IO_DATA_INTEGRITY;
  }
  zx_cache_flush(phys_mem.ptr(kernel_pa, kernel_blob.size), kernel_blob.size,
                 ZX_CACHE_FLUSH_DATA | ZX_CACHE_FLUSH_INSN);

  uint64_t ramdisk_pa = ram.ramdisk;
  uint32_t ramdisk_sz = ramdisk_blob.size;
  if (ramdisk_sz != 0) {
    // Host DTB window, not FIT `load` (stale addresses overlap the FIT).
    status = place_blob(dma, block_size, phys_mem, ram, ramdisk_blob, ramdisk_pa, ram.ramdisk_max,
                        "ramdisk");
    if (status != ZX_OK) {
      return status;
    }
    zx_cache_flush(phys_mem.ptr(ramdisk_pa, ramdisk_sz), ramdisk_sz, ZX_CACHE_FLUSH_DATA);
  }

  const uint64_t dtb_pa = ram.dtb;
  status = place_blob(dma, block_size, phys_mem, ram, fdt_blob, dtb_pa, ram.dtb_max, "dtb");
  if (status != ZX_OK) {
    return status;
  }
  void* dtb = phys_mem.ptr(dtb_pa, ram.dtb_max);
  if (fdt_check_header(dtb) != 0) {
    FX_LOGS(ERROR) << "FIT fdt image is not a DTB";
    return ZX_ERR_IO_DATA_INTEGRITY;
  }
  std::vector<uint8_t> expanded(ram.dtb_max);
  if (fdt_open_into(dtb, expanded.data(), static_cast<int>(expanded.size())) != 0) {
    FX_LOGS(ERROR) << "DTB does not fit load window 0x" << std::hex << ram.dtb_max;
    return ZX_ERR_NO_RESOURCES;
  }
  if (ramdisk_sz != 0) {
    int off = fdt_path_offset(expanded.data(), "/chosen");
    if (off < 0) {
      FX_LOGS(ERROR) << "DTB has no /chosen";
      return ZX_ERR_BAD_STATE;
    }
    if (fdt_setprop_u64(expanded.data(), off, "linux,initrd-start", ramdisk_pa) != 0 ||
        fdt_setprop_u64(expanded.data(), off, "linux,initrd-end", ramdisk_pa + ramdisk_sz) != 0) {
      FX_LOGS(ERROR) << "DTB linux,initrd-*";
      return ZX_ERR_NO_RESOURCES;
    }
  }
  if (fdt_pack(expanded.data()) != 0) {
    FX_LOGS(ERROR) << "DTB pack failed";
    return ZX_ERR_BAD_STATE;
  }
  const size_t dtb_sz = fdt_totalsize(expanded.data());
  if (dtb_sz > ram.dtb_max) {
    FX_LOGS(ERROR) << "packed DTB 0x" << std::hex << dtb_sz << " > window 0x" << ram.dtb_max;
    return ZX_ERR_NO_RESOURCES;
  }
  phys_mem.copy(dtb_pa, expanded.data(), dtb_sz);
  zx_cache_flush(dtb, dtb_sz, ZX_CACHE_FLUSH_DATA);

  FX_LOGS(INFO) << "Kernel:  0x" << std::hex << kernel_pa << " entry=0x" << kernel_pa;
  FX_LOGS(INFO) << "DTB:     0x" << std::hex << dtb_pa << "-0x" << (dtb_pa + dtb_sz);
  if (ramdisk_sz != 0) {
    FX_LOGS(INFO) << "Ramdisk: 0x" << std::hex << ramdisk_pa << "-0x" << (ramdisk_pa + ramdisk_sz)
                  << " initrd-end=0x" << (ramdisk_pa + ramdisk_sz);
  }

  *guest_ip = kernel_pa;
  *boot_ptr = dtb_pa;
  return ZX_OK;
}

}  // namespace

zx_status_t setup_bootloader(fuchsia::virtualization::GuestConfig* cfg, const PhysMem& phys_mem,
                             const DevMem& dev_mem, const std::vector<GuestMemoryRegion>& guest_mem,
                             const std::vector<PlatformDevice*>& devices, uintptr_t* guest_ip,
                             uintptr_t* boot_ptr) {
  (void)dev_mem;
  (void)guest_mem;
  (void)devices;

  if (!cfg->has_cmdline()) {
    FX_LOGS(ERROR) << "boot requires rooibok.guest= on the cmdline";
    return ZX_ERR_INVALID_ARGS;
  }
  auto kind = GuestKindFromCmdline(cfg->cmdline());
  if (!kind.has_value()) {
    FX_LOGS(ERROR) << "boot requires rooibok.guest=uos or rooibok.guest=aibox";
    return ZX_ERR_INVALID_ARGS;
  }
  auto ram = GuestDram(*kind);
  if (!ram.has_value()) {
    FX_LOGS(ERROR) << "host DTB /rooibok has no " << GuestKindName(*kind) << " dram";
    return ZX_ERR_NOT_FOUND;
  }
  if (ram->fit_name.empty()) {
    FX_LOGS(ERROR) << "FIT GPT name is empty";
    return ZX_ERR_NOT_FOUND;
  }

  fidl::ClientEnd<fuchsia_hardware_block_volume::Volume> volume;
  zx_status_t status = open_named_partition(ram->fit_name.c_str(), &volume);
  if (status != ZX_OK) {
    FX_LOGS(ERROR) << "GPT `" << ram->fit_name << "` not found";
    return status;
  }
  auto device = block_client::RemoteBlockDevice::Create(std::move(volume));
  if (device.is_error()) {
    FX_PLOGS(ERROR, device.error_value()) << "block session `" << ram->fit_name << "`";
    return device.error_value();
  }

  fuchsia_hardware_block::wire::BlockInfo info;
  status = device.value()->BlockGetInfo(&info);
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "block info `" << ram->fit_name << "`";
    return status;
  }
  const uint32_t block_size = info.block_size;
  const uint64_t part_size = static_cast<uint64_t>(block_size) * info.block_count;
  if (block_size == 0 || part_size == 0) {
    return ZX_ERR_IO_DATA_INTEGRITY;
  }

  std::vector<uint8_t> fit_hdr;
  status = read_fit_header(*device.value(), block_size, part_size, &fit_hdr);
  if (status != ZX_OK) {
    FX_LOGS(ERROR) << "Failed to read FIT from GPT `" << ram->fit_name << "`";
    return status;
  }
  BounceDma dma;
  status = dma.Init(device.value().get());
  if (status != ZX_OK) {
    FX_PLOGS(ERROR, status) << "bounce VMO";
    return status;
  }
  return unpack_fit(dma, block_size, part_size, phys_mem, *ram, fit_hdr.data(), fit_hdr.size(),
                    guest_ip, boot_ptr);
}

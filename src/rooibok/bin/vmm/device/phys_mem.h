// Copyright 2017 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_VIRTUALIZATION_BIN_VMM_DEVICE_PHYS_MEM_H_
#define SRC_VIRTUALIZATION_BIN_VMM_DEVICE_PHYS_MEM_H_

#include <lib/stdcompat/span.h>
#include <lib/syslog/cpp/macros.h>
#include <lib/zx/vmar.h>
#include <lib/zx/vmo.h>

#include <vector>

// For devices that can have their addresses anywhere we run a dynamic
// allocator that starts fairly high in the guest physical address space.
constexpr zx_gpaddr_t kFirstDynamicDeviceAddr = 0xb00000000;

// Arbitrarily large number used when restricting guest memory ranges. If a restricted range
// has this size, it means "restrict from the base address until +INF".
constexpr uint64_t kGuestMemoryAllRemainingRange = 1ul << 52;

struct GuestMemoryRegion {
  // Base address of a region of guest physical address space.
  zx_gpaddr_t base;
  // Size of a region of guest physical address space in bytes.
  uint64_t size;

  constexpr static bool CompareMinByBase(const GuestMemoryRegion& lhs,
                                         const GuestMemoryRegion& rhs) {
    return lhs.base < rhs.base;
  }

  bool HasOverlap(const GuestMemoryRegion& rhs) const {
    return ((base >= rhs.base && base < rhs.base + rhs.size) ||
            (base + size >= rhs.base && base + size < rhs.base + rhs.size));
  }
};

class PhysMem {
 public:
  // Initializes this PhysMem object with all of guest memory mapped into a child VMAR.
  zx_status_t Init(zx::vmo vmo);

  // Initializes this PhysMem object with only valid guest memory regions mapped into a child VMAR.
  // |vmo_offset_base| is subtracted from each region's GPA to get the VMO offset (0 for a VMO
  // that starts at GPA 0).
  zx_status_t Init(const std::vector<GuestMemoryRegion>& guest_mem, zx::vmo vmo,
                   uint64_t vmo_offset_base = 0);

  // Each region is a separate VMO mapped at GPA |region.base| (VMO offset 0).
  zx_status_t InitRegions(const std::vector<GuestMemoryRegion>& guest_mem,
                          std::vector<zx::vmo> vmos);

  ~PhysMem();

  const zx::vmo& vmo() const { return vmo_; }
  size_t size() const { return vmo_size_; }
#ifdef __ROOIBOK__
  const std::vector<GuestMemoryRegion>& regions() const { return regions_; }

  // Guest DRAM may be several mapped banks with unmapped holes between them
  // (SoC MMIO, etc.). vmo_size_ is last_bank_end, so off+n <= vmo_size_ can
  // still be a hole. Contains() requires the span to sit in one mapped bank.
  //
  // A load window that ends on a bank edge is legal. libc memcpy/memmove may
  // still ldp past the last mapped byte (alignment-dependent). copy/move/fill
  // store bytes through volatile so they never touch unmapped VA.
  //
  // True if [off, off+bytes) sits inside one mapped bank (not a VMAR hole).
  bool Contains(zx_vaddr_t off, size_t bytes) const {
    if (off + bytes < off) {
      return false;
    }
    // Init always fills regions_ now. Empty means a contiguous mapping.
    if (regions_.empty()) {
      return off + bytes <= vmo_size_;
    }
    if (bytes == 0) {
      for (const GuestMemoryRegion& r : regions_) {
        if (off >= r.base && off < r.base + r.size) {
          return true;
        }
      }
      return false;
    }
    const uint64_t end = static_cast<uint64_t>(off) + bytes;
    for (const GuestMemoryRegion& r : regions_) {
      if (off >= r.base && end <= r.base + r.size) {
        return true;
      }
    }
    return false;
  }

  // Guest RAM copies. Do not call memcpy here: musl may read past n.
  // Inline: device:lib is built without __ROOIBOK__; vmm/rbk define it.
  void copy(zx_vaddr_t dst, const void* src, size_t n) const {
    FX_CHECK(Contains(dst, n)) << "copy dest is outside of mapped guest DRAM";
    volatile uint8_t* d = static_cast<volatile uint8_t*>(ptr(dst, n));
    const uint8_t* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) {
      d[i] = s[i];
    }
  }
  void move(zx_vaddr_t dst, zx_vaddr_t src, size_t n) const {
    FX_CHECK(Contains(dst, n) && Contains(src, n)) << "move is outside of mapped guest DRAM";
    volatile uint8_t* d = static_cast<volatile uint8_t*>(ptr(dst, n));
    const volatile uint8_t* s = static_cast<const volatile uint8_t*>(ptr(src, n));
    if (d == s || n == 0) {
      return;
    }
    if (d < s) {
      for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
      }
    } else {
      for (size_t i = n; i > 0; --i) {
        d[i - 1] = s[i - 1];
      }
    }
  }
  void fill(zx_vaddr_t dst, uint8_t v, size_t n) const {
    FX_CHECK(Contains(dst, n)) << "fill dest is outside of mapped guest DRAM";
    volatile uint8_t* d = static_cast<volatile uint8_t*>(ptr(dst, n));
    for (size_t i = 0; i < n; ++i) {
      d[i] = v;
    }
  }

  // Drop a host mapping. Guest stage-2 is unchanged.
  zx_status_t Unmap(zx_vaddr_t off, size_t bytes) const {
    return child_vmar_.unmap(addr_ + off, bytes);
  }
#endif

  // Requests a pointer to the guest memory at the given offset, valid for the
  // given number of bytes.
  //
  // It is the caller's responsibility to only request offsets that are a
  // multiple of the object's alignment, otherwise this function will panic. If
  // alignment cannot be known you should either use `ptr` and copy in/out as
  // raw bytes, or use `read`, modify, and then `write`.
  template <typename T>
  T* aligned_as(zx_vaddr_t off, size_t bytes = sizeof(T)) const {
#ifdef __ROOIBOK__
    FX_CHECK(Contains(off, bytes)) << "Region is outside of mapped guest DRAM";
#else
    FX_CHECK(off + bytes >= off && off + bytes <= vmo_size_)
        << "Region is outside of guest physical memory";
#endif
    FX_CHECK(((addr_ + off) % alignof(T)) == 0) << "Offset would not be aligned";
    return reinterpret_cast<T*>(addr_ + off);
  }

  // Requests a raw pointer to the guest memory at the given offset, valid for
  // the given number of bytes.
  void* ptr(zx_vaddr_t off, size_t bytes) const {
#ifdef __ROOIBOK__
    // Not vmo_size_: that can include unmapped holes between banks (see Contains).
    FX_CHECK(Contains(off, bytes)) << "Region is outside of mapped guest DRAM";
#else
    FX_CHECK(off + bytes >= off && off + bytes <= vmo_size_)
        << "Region is outside of guest physical memory";
#endif
    return reinterpret_cast<void*>(addr_ + off);
  }

  // Read an object of type T from the guest memory.
  // This should only be used to read PoD objects.
  template <typename T>
  T read(zx_vaddr_t off) const {
    static_assert(std::is_trivially_copyable_v<T>);
    T temp;
    memcpy(&temp, ptr(off, sizeof(T)), sizeof(T));
    return temp;
  }

  // Write an object of type T to the guest memory.
  // This should only be used to write PoD objects.
  template <typename T>
  void write(zx_vaddr_t off, const T& val) const {
    static_assert(std::is_trivially_copyable_v<T>);
    memcpy(ptr(off, sizeof(T)), &val, sizeof(T));
  }

  template <typename T>
  zx_vaddr_t offset(T* ptr, size_t bytes = sizeof(T)) const {
    zx_vaddr_t off = reinterpret_cast<zx_vaddr_t>(ptr);
#ifdef __ROOIBOK__
    FX_CHECK(off >= addr_ && Contains(off - addr_, bytes))
        << "Pointer is not contained within mapped guest DRAM";
#else
    FX_CHECK(off + bytes >= off && off + bytes >= addr_ && (off + bytes - addr_ <= vmo_size_))
        << "Pointer is not contained within guest physical memory";
#endif
    return off - addr_;
  }

  // Requests a span covering the given range of memory.
  template <typename T>
  cpp20::span<T> span(zx_vaddr_t off, size_t count) const {
    return cpp20::span<T>(aligned_as<T>(off, sizeof(T) * count), count);
  }

 protected:
  zx::vmo vmo_;
  std::vector<zx::vmo> extra_vmos_;
  size_t vmo_size_ = 0;
  zx_vaddr_t addr_ = 0;
  zx::vmar child_vmar_;
  // Mapped banks. Always stored so Contains() works when device:lib (no
  // __ROOIBOK__) constructs PhysMem and vmm (with __ROOIBOK__) copies into it.
  std::vector<GuestMemoryRegion> regions_;
};

#endif  // SRC_VIRTUALIZATION_BIN_VMM_DEVICE_PHYS_MEM_H_

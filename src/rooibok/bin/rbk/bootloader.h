// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SRC_ROOIBOK_VMM_BOOTLOADER_H_
#define SRC_ROOIBOK_VMM_BOOTLOADER_H_

#include <fuchsia/virtualization/cpp/fidl.h>

#include "src/rooibok/bin/vmm/dev_mem.h"
#include "src/rooibok/bin/vmm/device/phys_mem.h"
#include "src/rooibok/bin/vmm/guest.h"
#include "src/rooibok/bin/vmm/platform_device.h"

// Load GPT uos / aibox FIT blobs (kernel/ramdisk/DTB) into guest DRAM
// via block FIFO, jump to Linux. x0 = DTB PA.
zx_status_t setup_bootloader(fuchsia::virtualization::GuestConfig* cfg, const PhysMem& phys_mem,
                             const DevMem& dev_mem, const std::vector<GuestMemoryRegion>& guest_mem,
                             const std::vector<PlatformDevice*>& devices, uintptr_t* guest_ip,
                             uintptr_t* boot_ptr);

#endif  // SRC_ROOIBOK_VMM_BOOTLOADER_H_

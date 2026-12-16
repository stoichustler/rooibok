/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 */
#pragma once

#include <stddef.h>
#include <lk/compiler.h>
#include <sys/types.h>

__BEGIN_CDECLS

/*
 * Firmware payload source for the BL33 bootloader.
 *
 * QEMU: fw_cfg. RK: GPT slots named LKBOOT_KERNEL_PART / LKBOOT_RAMDISK_PART.
 * Kernel is identified by the ARM64 Linux Image magic; ramdisk by ZBI
 * container magic (or the GPT slot size if the header has no size).
 */
#ifndef LKBOOT_KERNEL_PART
#define LKBOOT_KERNEL_PART "kernel"
#endif
#ifndef LKBOOT_RAMDISK_PART
#define LKBOOT_RAMDISK_PART "ramdisk"
#endif

status_t firmware_kernel_size(size_t *out_size);
status_t firmware_ramdisk_size(size_t *out_size);
status_t firmware_load_kernel(void *dst, size_t len);
status_t firmware_load_ramdisk(void *dst, size_t len);

__END_CDECLS

/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * [20261215] FIT already in guest RAM (VMM loaded clout-*). No eMMC.
 */
#include "firmware.h"

#include <arch.h>
#include <lk/debug.h>
#include <lk/err.h>
#include <platform/rockchip.h>
#include <string.h>
#if WITH_KERNEL_VM
#include <arch/mmu.h>
#include <kernel/vm.h>
#endif

#ifndef VBOOT_FIT_PHYS
#error "firmware-ram.c needs VBOOT_FIT_PHYS"
#endif

#define SECTOR_SIZE 512

static void *fit_va(uint64_t off) {
    paddr_t pa = (paddr_t)(VBOOT_FIT_PHYS + off);
#if WITH_KERNEL_VM
    void *va = paddr_to_kvaddr(pa);
    if (va && vaddr_to_paddr(va)) {
        return va;
    }
    return (void *)(KERNEL_BASE + (pa - MEMORY_BASE_PHYS));
#else
    return (void *)pa;
#endif
}

status_t firmware_part_find(const char *name, uint32_t *lba, uint32_t *sectors) {
    (void)name;
    if (!lba || !sectors) {
        return ERR_INVALID_ARGS;
    }
    dprintf(INFO, "vboot: FIT in RAM pa 0x%lx (%s)\n",
            (unsigned long)VBOOT_FIT_PHYS, name ? name : "");
    *lba = 0;
    *sectors = 0x20000u; /* 64 MiB GPT slot */
    return NO_ERROR;
}

status_t firmware_read(uint32_t lba, uint32_t sectors, uint64_t off, void *dst,
                       size_t len) {
    uint64_t part_bytes = (uint64_t)sectors * SECTOR_SIZE;
    const void *src;

    (void)lba;
    if (!dst || len == 0) {
        return ERR_INVALID_ARGS;
    }
    if (off >= part_bytes || len > part_bytes - off) {
        return ERR_TOO_BIG;
    }
    src = fit_va(off);
    if (!src) {
        return ERR_NOT_FOUND;
    }
    memcpy(dst, src, len);
    return NO_ERROR;
}

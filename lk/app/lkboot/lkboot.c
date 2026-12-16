/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * BL33 bootloader, following lk2 app/mt_boot:
 *   boot_linux_from_firmware()  load kernel image + ramdisk
 *   boot_linux_fdt()            fill /chosen, lkbootloader
 *
 * Kernel  = ARM64 Linux Image (boot-shim, Linux, … — identified by magic)
 * Ramdisk = ZBI or raw initrd
 *
 * Load addresses and GPT names come from platform/lkboot.h.
 */
#include "firmware.h"

#include <app.h>
#include <app/lkboot.h>
#include <arch.h>
#include <arch/arm64.h>
#include <arch/mmu.h>
#include <arch/ops.h>
#if WITH_KERNEL_VM
#include <kernel/vm.h>
#endif
#include <libfdt.h>
#include <lk/debug.h>
#include <lk/err.h>
#include <lk/list.h>
#include <lk/trace.h>
#include <platform/lkboot.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LOCAL_TRACE 0

#define ARM64_IMAGE_MAGIC 0x644d5241u /* "ARM\x64" little-endian */

#define DTB_MAX_SIZE         LKBOOT_DTB_MAX
#define KERNEL_IMAGE_PHYS    LKBOOT_KERNEL_PHYS
#define KERNEL_IMAGE_MAX     LKBOOT_KERNEL_MAX
#define RAMDISK_PHYS         LKBOOT_RAMDISK_PHYS
#define RAMDISK_MAX          LKBOOT_RAMDISK_MAX

const void *get_fdt(void);

static bool is_arm64_linux_image(const void *buf, size_t len) {
    uint32_t magic;

    if (len < 0x40) {
        return false;
    }
    memcpy(&magic, (const uint8_t *)buf + 0x38, sizeof(magic));
    return magic == ARM64_IMAGE_MAGIC;
}

static void *map_payload(const char *name, paddr_t pa, size_t size) {
#if WITH_KERNEL_VM
    void *va = paddr_to_kvaddr(pa);
    status_t err = NO_ERROR;
    struct list_node list = LIST_INITIAL_VALUE(list);
    size_t pages = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
    size_t got;

    got = pmm_alloc_range(pa, pages, &list);
    if (got != pages) {
        dprintf(INFO, "lkboot: pmm_alloc_range %s 0x%lx x %zu got %zu\n",
                name, (unsigned long)pa, pages, got);
    }

    if (!va || !vaddr_to_paddr(va)) {
        va = (void *)(KERNEL_BASE + (pa - MEMORY_BASE_PHYS));
        err = vmm_alloc_physical(vmm_get_kernel_aspace(), name,
                                 ROUNDUP(size, PAGE_SIZE), &va, PAGE_SIZE_SHIFT, pa,
                                 VMM_FLAG_VALLOC_SPECIFIC,
                                 ARCH_MMU_FLAG_PERM_READ | ARCH_MMU_FLAG_PERM_WRITE |
                                     ARCH_MMU_FLAG_CACHED);
        if (err != NO_ERROR) {
            panic("lkboot: map %s pa 0x%lx failed: %d\n", name, (unsigned long)pa, err);
        }
    }
    return va;
#else
    (void)name;
    (void)size;
    return (void *)pa;
#endif
}

static status_t patch_chosen_initrd(void *fdt, paddr_t initrd_pa, size_t initrd_sz) {
    int totalsize = fdt_totalsize(fdt);
    int bufsize = totalsize + 256;
    int offset;
    int err;

    if (bufsize > (int)DTB_MAX_SIZE) {
        bufsize = (int)DTB_MAX_SIZE;
    }
    err = fdt_open_into(fdt, fdt, bufsize);
    if (err < 0) {
        dprintf(CRITICAL, "lkboot: fdt_open_into failed: %d\n", err);
        return ERR_INVALID_ARGS;
    }

    offset = fdt_path_offset(fdt, "/chosen");
    if (offset < 0) {
        offset = fdt_add_subnode(fdt, 0, "chosen");
    }
    if (offset < 0) {
        dprintf(CRITICAL, "lkboot: no /chosen node\n");
        return ERR_NOT_FOUND;
    }

    err = fdt_setprop_u64(fdt, offset, "linux,initrd-start", (uint64_t)initrd_pa);
    if (err < 0) {
        return ERR_GENERIC;
    }
    err = fdt_setprop_u64(fdt, offset, "linux,initrd-end",
                          (uint64_t)initrd_pa + initrd_sz);
    if (err < 0) {
        return ERR_GENERIC;
    }
    err = fdt_pack(fdt);
    if (err < 0) {
        return ERR_GENERIC;
    }
    arch_clean_cache_range((addr_t)fdt, ROUNDUP((size_t)fdt_totalsize(fdt), CACHE_LINE));
    return NO_ERROR;
}

int boot_linux_fdt(void *kernel, paddr_t kernel_pa, void *ramdisk,
                   paddr_t ramdisk_pa, unsigned int ramdisk_sz) {
    void *fdt = (void *)get_fdt();
    paddr_t dtb_pa;

    if (!fdt || fdt_check_header(fdt) != 0) {
        panic("lkboot: no FDT at %p\n", fdt);
    }
    if (!is_arm64_linux_image(kernel, 0x40)) {
        panic("lkboot: kernel at pa 0x%lx is not an ARM64 Linux Image\n",
              (unsigned long)kernel_pa);
    }

    if (ramdisk && ramdisk_sz) {
        if (patch_chosen_initrd(fdt, ramdisk_pa, ramdisk_sz) != NO_ERROR) {
            panic("lkboot: failed to set linux,initrd-* on the FDT\n");
        }
    }

#if WITH_KERNEL_VM
    dtb_pa = vaddr_to_paddr(fdt);
    if (dtb_pa == 0) {
        dtb_pa = (paddr_t)fdt;
    }
#else
    dtb_pa = (paddr_t)fdt;
#endif

    dprintf(ALWAYS, "lkboot: kernel  pa 0x%lx\n",
            (unsigned long)kernel_pa);
    dprintf(ALWAYS, "lkboot: ramdisk pa 0x%lx size 0x%x\n",
            (unsigned long)ramdisk_pa, ramdisk_sz);
    dprintf(ALWAYS, "lkboot: dtb     pa 0x%lx\n",
            (unsigned long)dtb_pa);
    dprintf(ALWAYS, "lkboot: Jumping to Kernel at EL%u\n", arm64_current_el());

    /* x0 = DTB. Shim stores x3 as bootmode (zircon BOOTMODE_AHYP = 2). */
    lkbootloader(kernel, dtb_pa, 0, 0, 2);
    return 0;
}

int boot_linux_from_firmware(void) {
    size_t kernel_sz = 0;
    size_t ramdisk_sz = 0;
    void *kernel_va;
    void *ramdisk_va;
    status_t err;

    err = firmware_kernel_size(&kernel_sz);
    if (err != NO_ERROR || kernel_sz == 0 || kernel_sz > KERNEL_IMAGE_MAX) {
        panic("lkboot: no kernel payload (err %d size %zu max %zu)\n",
              err, kernel_sz, (size_t)KERNEL_IMAGE_MAX);
    }

    kernel_va = map_payload("vm_kernel", KERNEL_IMAGE_PHYS, kernel_sz);
    ramdisk_va = NULL;

    err = firmware_load_kernel(kernel_va, kernel_sz);
    if (err != NO_ERROR) {
        panic("lkboot: firmware_load_kernel failed: %d\n", err);
    }
    arch_clean_cache_range((addr_t)kernel_va, ROUNDUP(kernel_sz, CACHE_LINE));

    /* Combo already has bootfs; ramdisk slot is optional. */
    err = firmware_ramdisk_size(&ramdisk_sz);
    if (err == NO_ERROR && ramdisk_sz > 0 && ramdisk_sz <= RAMDISK_MAX) {
        ramdisk_va = map_payload("vm_ramdisk", RAMDISK_PHYS, ramdisk_sz);
        if (firmware_load_ramdisk(ramdisk_va, ramdisk_sz) != NO_ERROR) {
            panic("lkboot: firmware_load_ramdisk failed\n");
        }
        arch_clean_cache_range((addr_t)ramdisk_va, ROUNDUP(ramdisk_sz, CACHE_LINE));
    } else {
        ramdisk_sz = 0;
    }

    return boot_linux_fdt(kernel_va, KERNEL_IMAGE_PHYS, ramdisk_va, RAMDISK_PHYS,
                          (unsigned int)ramdisk_sz);
}

void notify_boot_linux(void) {
    boot_linux_from_firmware();
}

void lkboot_init(const struct app_descriptor *app) {
    (void)app;
}

APP_START(lkboot)
    .init = lkboot_init,
    .entry = NULL,
APP_END

#if WITH_LIB_CONSOLE
#include <lk/console_cmd.h>

static int cmd_lkboot(int argc, const console_cmd_args *argv) {
    (void)argc;
    (void)argv;
    notify_boot_linux();
    return 0;
}

STATIC_COMMAND_START
STATIC_COMMAND("lkboot", "load GPT kernel and jump to Momentum OS", &cmd_lkboot)
STATIC_COMMAND_END(lkboot);
#endif

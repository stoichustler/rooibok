/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * aibox-vboot product: GPT FIT -> Linux. Not lkboot (Momentum OS).
 *
 * [20261214] External FIT (mkimage -E): fdt_totalsize is the FDT only, not
 * the whole image. Payloads are data-position+data-size (or embedded data).
 * boot.its load 0xffffff00/0xffffff01 means we pick platform addrs.
 */
#include "firmware.h"

#include <app.h>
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
#include <platform/lkboot.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SECTOR_SIZE       512
#define ARM64_IMAGE_MAGIC 0x644d5241u /* "ARM\x64" little-endian */

#define KERNEL_IMAGE_PHYS LKBOOT_KERNEL_PHYS
#define KERNEL_IMAGE_MAX  LKBOOT_KERNEL_MAX
#define RAMDISK_PHYS      LKBOOT_RAMDISK_PHYS
#define RAMDISK_MAX       LKBOOT_RAMDISK_MAX

/* [20261214] Edge2 DTB is ~264KiB. Do not reuse LKBOOT_DTB_MAX (64KiB). */
#define VBOOT_DTB_MAX 0x00080000UL
#define FIT_HDR_MAX   0x00010000UL

static uint8_t fit_hdr[FIT_HDR_MAX] __ALIGNED(8);
static uint8_t dtb_buf[VBOOT_DTB_MAX] __ALIGNED(8);

struct fit_blob {
    const void *embedded;
    uint32_t pos;
    uint32_t size;
    bool external;
};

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
        dprintf(INFO, "vboot: pmm_alloc_range %s 0x%lx x %zu got %zu\n",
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
            dprintf(CRITICAL, "vboot: map %s pa 0x%lx failed: %d\n",
                    name, (unsigned long)pa, err);
            return NULL;
        }
    }
    return va;
#else
    (void)name;
    (void)size;
    return (void *)pa;
#endif
}

static paddr_t va_to_pa(void *va) {
#if WITH_KERNEL_VM
    paddr_t pa = vaddr_to_paddr(va);
    if (pa != 0) {
        return pa;
    }
#endif
    return (paddr_t)va;
}

static status_t patch_chosen_initrd(void *fdt, paddr_t initrd_pa, size_t initrd_sz) {
    int offset;
    int err;

    err = fdt_open_into(fdt, fdt, (int)VBOOT_DTB_MAX);
    if (err < 0) {
        dprintf(CRITICAL, "vboot: fdt_open_into failed: %d\n", err);
        return ERR_INVALID_ARGS;
    }

    offset = fdt_path_offset(fdt, "/chosen");
    if (offset < 0) {
        offset = fdt_add_subnode(fdt, 0, "chosen");
    }
    if (offset < 0) {
        dprintf(CRITICAL, "vboot: no /chosen node\n");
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
    return NO_ERROR;
}

static status_t fit_u32(const void *fit, int node, const char *name, uint32_t *out) {
    int len = 0;
    const fdt32_t *p = fdt_getprop(fit, node, name, &len);

    if (!p || len < (int)sizeof(fdt32_t)) {
        return ERR_NOT_FOUND;
    }
    *out = fdt32_to_cpu(*p);
    return NO_ERROR;
}

static int fit_image_node(const void *fit, const char *name) {
    int images = fdt_path_offset(fit, "/images");

    if (images < 0) {
        return images;
    }
    return fdt_subnode_offset(fit, images, name);
}

static status_t fit_image_blob(const void *fit, size_t fit_len, int node,
                               struct fit_blob *out) {
    int len = 0;
    const void *data = fdt_getprop(fit, node, "data", &len);
    uint32_t pos, size;

    memset(out, 0, sizeof(*out));
    if (data && len > 0) {
        uintptr_t start = (uintptr_t)data;
        uintptr_t end = start + (uintptr_t)len;
        uintptr_t buf = (uintptr_t)fit;
        uintptr_t buf_end = buf + fit_len;

        if (start < buf || end > buf_end) {
            dprintf(CRITICAL, "vboot: embedded FIT data not in header buffer\n");
            return ERR_TOO_BIG;
        }
        out->embedded = data;
        out->size = (uint32_t)len;
        out->external = false;
        return NO_ERROR;
    }

    if (fit_u32(fit, node, "data-position", &pos) != NO_ERROR ||
        fit_u32(fit, node, "data-size", &size) != NO_ERROR || size == 0) {
        return ERR_NOT_FOUND;
    }
    out->pos = pos;
    out->size = size;
    out->external = true;
    return NO_ERROR;
}

static status_t load_blob(uint32_t lba, uint32_t sectors, const struct fit_blob *b,
                          void *dst, size_t dst_max) {
    if (b->size == 0 || b->size > dst_max) {
        dprintf(CRITICAL, "vboot: image size %u (max %zu)\n", b->size, dst_max);
        return ERR_TOO_BIG;
    }
    if (b->external) {
        return firmware_read(lba, sectors, b->pos, dst, b->size);
    }
    memcpy(dst, b->embedded, b->size);
    return NO_ERROR;
}

static status_t load_fit_hdr(uint32_t lba, uint32_t sectors, size_t *out_len) {
    uint32_t totalsize;
    status_t err;

    err = firmware_read(lba, sectors, 0, fit_hdr, SECTOR_SIZE);
    if (err != NO_ERROR) {
        dprintf(CRITICAL, "vboot: FIT header read failed %d\n", err);
        return err;
    }
    if (fdt_check_header(fit_hdr) != 0) {
        dprintf(CRITICAL, "vboot: partition is not a FIT (FDT magic missing)\n");
        return ERR_NOT_VALID;
    }

    totalsize = fdt_totalsize(fit_hdr);
    if (totalsize < sizeof(struct fdt_header)) {
        return ERR_NOT_VALID;
    }
    if (totalsize > FIT_HDR_MAX) {
        /* External FIT still parses; internal data[] would not fit. */
        totalsize = FIT_HDR_MAX;
    }
    if (totalsize > SECTOR_SIZE) {
        err = firmware_read(lba, sectors, 0, fit_hdr, totalsize);
        if (err != NO_ERROR) {
            dprintf(CRITICAL, "vboot: FIT FDT read failed %d\n", err);
            return err;
        }
    }
    *out_len = totalsize;
    return NO_ERROR;
}

static status_t conf_images(const void *fit, const char **kernel, const char **fdt,
                            const char **ramdisk) {
    int confs, conf, len;
    const char *def;

    *kernel = NULL;
    *fdt = NULL;
    *ramdisk = NULL;

    confs = fdt_path_offset(fit, "/configurations");
    if (confs < 0) {
        dprintf(CRITICAL, "vboot: no /configurations\n");
        return ERR_NOT_FOUND;
    }
    def = fdt_getprop(fit, confs, "default", &len);
    if (!def) {
        dprintf(CRITICAL, "vboot: no /configurations/default\n");
        return ERR_NOT_FOUND;
    }
    conf = fdt_subnode_offset(fit, confs, def);
    if (conf < 0) {
        dprintf(CRITICAL, "vboot: missing conf '%s'\n", def);
        return ERR_NOT_FOUND;
    }

    *kernel = fdt_getprop(fit, conf, "kernel", &len);
    *fdt = fdt_getprop(fit, conf, "fdt", &len);
    if (!*kernel || !*fdt) {
        dprintf(CRITICAL, "vboot: conf '%s' needs kernel and fdt\n", def);
        return ERR_NOT_FOUND;
    }
    *ramdisk = fdt_getprop(fit, conf, "ramdisk", &len);
    return NO_ERROR;
}

static status_t vboot_fit(void) {
    uint32_t lba = 0;
    uint32_t sectors = 0;
    size_t fit_len = 0;
    const char *kernel_name;
    const char *fdt_name;
    const char *ramdisk_name;
    struct fit_blob kernel_blob;
    struct fit_blob fdt_blob;
    struct fit_blob ramdisk_blob;
    void *kernel_va;
    void *ramdisk_va = NULL;
    paddr_t dtb_pa;
    int node;
    status_t err;

    dprintf(ALWAYS, "vboot: firmware %s\n", VBOOT_FIT_PART);

    err = firmware_part_find(VBOOT_FIT_PART, &lba, &sectors);
    if (err != NO_ERROR) {
        return err;
    }

    err = load_fit_hdr(lba, sectors, &fit_len);
    if (err != NO_ERROR) {
        return err;
    }

    err = conf_images(fit_hdr, &kernel_name, &fdt_name, &ramdisk_name);
    if (err != NO_ERROR) {
        return err;
    }

    node = fit_image_node(fit_hdr, kernel_name);
    if (node < 0 || fit_image_blob(fit_hdr, fit_len, node, &kernel_blob) != NO_ERROR) {
        dprintf(CRITICAL, "vboot: kernel image '%s' not found\n", kernel_name);
        return ERR_NOT_FOUND;
    }
    node = fit_image_node(fit_hdr, fdt_name);
    if (node < 0 || fit_image_blob(fit_hdr, fit_len, node, &fdt_blob) != NO_ERROR) {
        dprintf(CRITICAL, "vboot: fdt image '%s' not found\n", fdt_name);
        return ERR_NOT_FOUND;
    }
    if (ramdisk_name) {
        node = fit_image_node(fit_hdr, ramdisk_name);
        if (node < 0 ||
            fit_image_blob(fit_hdr, fit_len, node, &ramdisk_blob) != NO_ERROR) {
            dprintf(CRITICAL, "vboot: ramdisk image '%s' not found\n", ramdisk_name);
            return ERR_NOT_FOUND;
        }
    } else {
        memset(&ramdisk_blob, 0, sizeof(ramdisk_blob));
    }

    kernel_va = map_payload("vm_kernel", KERNEL_IMAGE_PHYS, kernel_blob.size);
    if (!kernel_va) {
        return ERR_NO_MEMORY;
    }
    err = load_blob(lba, sectors, &kernel_blob, kernel_va, KERNEL_IMAGE_MAX);
    if (err != NO_ERROR) {
        dprintf(CRITICAL, "vboot: kernel load failed %d\n", err);
        return err;
    }
    if (!is_arm64_linux_image(kernel_va, kernel_blob.size)) {
        dprintf(CRITICAL, "vboot: kernel is not an ARM64 Linux Image\n");
        return ERR_NOT_VALID;
    }
    arch_clean_cache_range((addr_t)kernel_va, ROUNDUP(kernel_blob.size, CACHE_LINE));
    dprintf(ALWAYS, "vboot: loaded kernel %u bytes at pa 0x%lx\n",
            kernel_blob.size, (unsigned long)KERNEL_IMAGE_PHYS);

    if (ramdisk_blob.size) {
        ramdisk_va = map_payload("vm_ramdisk", RAMDISK_PHYS, ramdisk_blob.size);
        if (!ramdisk_va) {
            return ERR_NO_MEMORY;
        }
        /* gzip stays packed; Linux decompresses the initrd. */
        err = load_blob(lba, sectors, &ramdisk_blob, ramdisk_va, RAMDISK_MAX);
        if (err != NO_ERROR) {
            dprintf(CRITICAL, "vboot: ramdisk load failed %d\n", err);
            return err;
        }
        arch_clean_cache_range((addr_t)ramdisk_va, ROUNDUP(ramdisk_blob.size, CACHE_LINE));
        dprintf(ALWAYS, "vboot: loaded ramdisk %u bytes at pa 0x%lx\n",
                ramdisk_blob.size, (unsigned long)RAMDISK_PHYS);
    }

    err = load_blob(lba, sectors, &fdt_blob, dtb_buf, VBOOT_DTB_MAX);
    if (err != NO_ERROR) {
        dprintf(CRITICAL, "vboot: fdt load failed %d\n", err);
        return err;
    }
    if (fdt_check_header(dtb_buf) != 0) {
        dprintf(CRITICAL, "vboot: FIT fdt image is not a DTB\n");
        return ERR_NOT_VALID;
    }

    if (ramdisk_blob.size) {
        if (patch_chosen_initrd(dtb_buf, RAMDISK_PHYS, ramdisk_blob.size) != NO_ERROR) {
            dprintf(CRITICAL, "vboot: failed to set linux,initrd-*\n");
            return ERR_GENERIC;
        }
    }
    arch_clean_cache_range((addr_t)dtb_buf,
                           ROUNDUP((size_t)fdt_totalsize(dtb_buf), CACHE_LINE));

    dtb_pa = va_to_pa(dtb_buf);

    dprintf(ALWAYS, "vboot: kernel  pa 0x%lx\n", (unsigned long)KERNEL_IMAGE_PHYS);
    dprintf(ALWAYS, "vboot: ramdisk pa 0x%lx size 0x%x\n",
            (unsigned long)RAMDISK_PHYS, ramdisk_blob.size);
    dprintf(ALWAYS, "vboot: dtb     pa 0x%lx\n", (unsigned long)dtb_pa);
    dprintf(ALWAYS, "vboot: Jumping to Kernel at EL%u\n", arm64_current_el());

    lkbootloader(kernel_va, dtb_pa, 0, 0, 2);
    return NO_ERROR;
}

static void vboot_init(const struct app_descriptor *app) {
    (void)app;
#if defined(VBOOT_FIT_PHYS) && WITH_KERNEL_VM
    {
        /* [20261215] Pin VMM-loaded FIT; heap must not reuse those pages. */
        struct list_node list = LIST_INITIAL_VALUE(list);
        size_t pages = 0x04000000UL / PAGE_SIZE;
        (void)pmm_alloc_range((paddr_t)VBOOT_FIT_PHYS, pages, &list);
    }
#endif
}

#if VBOOT_AUTORUN
static void vboot_entry(const struct app_descriptor *app, void *args) {
    (void)app;
    (void)args;
    (void)vboot_fit();
}

APP_START(vboot)
    .init = vboot_init,
    .entry = vboot_entry,
APP_END
#else
APP_START(vboot)
    .init = vboot_init,
    .entry = NULL,
APP_END

#if WITH_LIB_CONSOLE
#include <lk/console_cmd.h>

static int cmd_vboot(int argc, const console_cmd_args *argv) {
    (void)argc;
    (void)argv;
    return vboot_fit();
}

STATIC_COMMAND_START
STATIC_COMMAND("vboot", "load GPT FIT and jump to Linux", &cmd_vboot)
STATIC_COMMAND_END(vboot);
#endif
#endif

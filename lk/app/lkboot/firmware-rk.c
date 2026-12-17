/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * Rockchip payload: GPT slot LKBOOT_KERNEL_PART (`rooibok`) is an external
 * FIT (mkimage -E). Kernel and ramdisk come from that FIT; the board DTB
 * stays the embedded one in lkboot.c.
 */
#include "firmware.h"

#include <libfdt.h>
#include <lk/debug.h>
#include <lk/err.h>
#include <platform/lkboot.h>
#include <platform/mmc.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SECTOR_SIZE         512
#define GPT_ENTRIES_LBA     2
#define GPT_ENTRY_SIZE      128
#define GPT_NAME_LEN        36
#define FIT_LBA_DEFAULT     0x8000u
#define FIT_SECTORS_DEFAULT 0x40000u /* 128 MiB */
#define FIT_HDR_MAX         0x10000u

struct fit_blob {
    const void *embedded;
    uint32_t pos;
    uint32_t size;
    bool external;
};

static uint8_t fit_hdr[FIT_HDR_MAX] __ALIGNED(8);

static struct {
    bool probed;
    uint32_t lba;
    uint32_t sectors;
    struct fit_blob kernel;
    struct fit_blob ramdisk;
} fit;

static void utf16le_to_ascii(const uint16_t *src, char *dst, size_t dstlen) {
    size_t i;

    for (i = 0; i + 1 < dstlen && i < GPT_NAME_LEN; i++) {
        uint16_t c = src[i];
        if (c == 0) {
            break;
        }
        dst[i] = (c < 128) ? (char)c : '?';
    }
    dst[i] = 0;
}

static status_t gpt_find(const char *want, uint32_t *lba, uint32_t *sectors) {
    uint8_t entries[SECTOR_SIZE * 2];
    status_t err;

    *lba = FIT_LBA_DEFAULT;
    *sectors = FIT_SECTORS_DEFAULT;

    err = rk_mmc_init();
    if (err != NO_ERROR) {
        dprintf(INFO, "lkboot: mmc init failed, using default LBAs\n");
        return NO_ERROR;
    }

    err = rk_mmc_read(GPT_ENTRIES_LBA, entries, 2);
    if (err != NO_ERROR) {
        dprintf(INFO, "lkboot: GPT read failed, using default LBAs\n");
        return NO_ERROR;
    }

    for (size_t i = 0; i < (sizeof(entries) / GPT_ENTRY_SIZE); i++) {
        const uint8_t *e = entries + i * GPT_ENTRY_SIZE;
        uint64_t start, end;
        char name[GPT_NAME_LEN + 1];

        memcpy(&start, e + 32, sizeof(start));
        memcpy(&end, e + 40, sizeof(end));
        utf16le_to_ascii((const uint16_t *)(e + 56), name, sizeof(name));
        if (name[0] == 0 || end < start) {
            continue;
        }
        dprintf(INFO, "lkboot: gpt %s lba 0x%x\n", name, (uint32_t)start);
        if (strcmp(name, want) == 0) {
            *lba = (uint32_t)start;
            *sectors = (uint32_t)(end - start + 1);
            return NO_ERROR;
        }
    }

    dprintf(INFO, "lkboot: GPT has no '%s', using LBA 0x%x\n", want, *lba);
    return NO_ERROR;
}

static status_t part_read(uint64_t off, void *dst, size_t len) {
    uint8_t sec[SECTOR_SIZE];
    uint8_t *out = dst;
    uint64_t part_bytes = (uint64_t)fit.sectors * SECTOR_SIZE;
    status_t err;

    if (!dst || len == 0) {
        return ERR_INVALID_ARGS;
    }
    if (fit.sectors == 0 || off >= part_bytes || len > part_bytes - off) {
        return ERR_TOO_BIG;
    }

    while (len) {
        uint32_t slba = fit.lba + (uint32_t)(off / SECTOR_SIZE);
        uint32_t skip = (uint32_t)(off % SECTOR_SIZE);
        size_t chunk;

        if (skip != 0) {
            chunk = SECTOR_SIZE - skip;
            if (chunk > len) {
                chunk = len;
            }
            err = rk_mmc_read(slba, sec, 1);
            if (err != NO_ERROR) {
                return err;
            }
            memcpy(out, sec + skip, chunk);
        } else if (len >= SECTOR_SIZE) {
            size_t nsec = len / SECTOR_SIZE;
            err = rk_mmc_read(slba, out, nsec);
            if (err != NO_ERROR) {
                return err;
            }
            chunk = nsec * SECTOR_SIZE;
        } else {
            err = rk_mmc_read(slba, sec, 1);
            if (err != NO_ERROR) {
                return err;
            }
            memcpy(out, sec, len);
            chunk = len;
        }
        out += chunk;
        off += chunk;
        len -= chunk;
    }
    return NO_ERROR;
}

static status_t fit_u32(const void *blob, int node, const char *name, uint32_t *out) {
    int len = 0;
    const fdt32_t *p = fdt_getprop(blob, node, name, &len);

    if (!p || len < (int)sizeof(fdt32_t)) {
        return ERR_NOT_FOUND;
    }
    *out = fdt32_to_cpu(*p);
    return NO_ERROR;
}

static int fit_image_node(const void *blob, const char *name) {
    int images = fdt_path_offset(blob, "/images");

    if (images < 0) {
        return images;
    }
    return fdt_subnode_offset(blob, images, name);
}

static status_t fit_image_blob(const void *blob, size_t fit_len, int node,
                               struct fit_blob *out) {
    int len = 0;
    const void *data = fdt_getprop(blob, node, "data", &len);
    uint32_t size, pos, off;

    memset(out, 0, sizeof(*out));
    if (data && len > 0) {
        uintptr_t start = (uintptr_t)data;
        uintptr_t end = start + (uintptr_t)len;
        uintptr_t buf = (uintptr_t)blob;
        uintptr_t buf_end = buf + fit_len;

        if (start < buf || end > buf_end) {
            return ERR_TOO_BIG;
        }
        out->embedded = data;
        out->size = (uint32_t)len;
        out->external = false;
        return NO_ERROR;
    }

    if (fit_u32(blob, node, "data-size", &size) != NO_ERROR || size == 0) {
        return ERR_NOT_FOUND;
    }
    /* mkimage -E writes data-offset from the 4-byte-aligned FDT end.
     * data-position is the absolute offset from the start of the FIT. */
    if (fit_u32(blob, node, "data-position", &pos) == NO_ERROR) {
        out->pos = pos;
    } else if (fit_u32(blob, node, "data-offset", &off) == NO_ERROR) {
        pos = fdt_totalsize(blob);
        pos = (pos + 3u) & ~3u;
        out->pos = pos + off;
    } else {
        return ERR_NOT_FOUND;
    }
    out->size = size;
    out->external = true;
    return NO_ERROR;
}

static status_t conf_images(const void *blob, const char **kernel, const char **ramdisk) {
    int confs, conf, len;
    const char *def;

    *kernel = NULL;
    *ramdisk = NULL;

    confs = fdt_path_offset(blob, "/configurations");
    if (confs < 0) {
        return ERR_NOT_FOUND;
    }
    def = fdt_getprop(blob, confs, "default", &len);
    if (!def) {
        return ERR_NOT_FOUND;
    }
    conf = fdt_subnode_offset(blob, confs, def);
    if (conf < 0) {
        return ERR_NOT_FOUND;
    }
    *kernel = fdt_getprop(blob, conf, "kernel", &len);
    if (!*kernel) {
        return ERR_NOT_FOUND;
    }
    *ramdisk = fdt_getprop(blob, conf, "ramdisk", &len);
    return NO_ERROR;
}

static status_t load_fit(void) {
    const char *kernel_name;
    const char *ramdisk_name;
    uint32_t totalsize;
    size_t fit_len;
    int node;
    status_t err;

    if (fit.probed) {
        return fit.kernel.size ? NO_ERROR : ERR_NOT_FOUND;
    }
    fit.probed = true;

    err = gpt_find(LKBOOT_KERNEL_PART, &fit.lba, &fit.sectors);
    if (err != NO_ERROR) {
        return err;
    }

    err = part_read(0, fit_hdr, SECTOR_SIZE);
    if (err != NO_ERROR) {
        dprintf(CRITICAL, "lkboot: FIT header read failed %d\n", err);
        return err;
    }
    if (fdt_check_header(fit_hdr) != 0) {
        dprintf(CRITICAL, "lkboot: '%s' is not a FIT\n", LKBOOT_KERNEL_PART);
        return ERR_NOT_VALID;
    }

    totalsize = fdt_totalsize(fit_hdr);
    if (totalsize < sizeof(struct fdt_header)) {
        return ERR_NOT_VALID;
    }
    if (totalsize > FIT_HDR_MAX) {
        totalsize = FIT_HDR_MAX;
    }
    if (totalsize > SECTOR_SIZE) {
        err = part_read(0, fit_hdr, totalsize);
        if (err != NO_ERROR) {
            dprintf(CRITICAL, "lkboot: FIT FDT read failed %d\n", err);
            return err;
        }
    }
    fit_len = totalsize;

    err = conf_images(fit_hdr, &kernel_name, &ramdisk_name);
    if (err != NO_ERROR) {
        dprintf(CRITICAL, "lkboot: FIT has no kernel image\n");
        return err;
    }

    node = fit_image_node(fit_hdr, kernel_name);
    if (node < 0 || fit_image_blob(fit_hdr, fit_len, node, &fit.kernel) != NO_ERROR) {
        dprintf(CRITICAL, "lkboot: kernel image '%s' not found\n", kernel_name);
        return ERR_NOT_FOUND;
    }
    if (ramdisk_name) {
        node = fit_image_node(fit_hdr, ramdisk_name);
        if (node < 0 ||
            fit_image_blob(fit_hdr, fit_len, node, &fit.ramdisk) != NO_ERROR) {
            dprintf(CRITICAL, "lkboot: ramdisk image '%s' not found\n", ramdisk_name);
            return ERR_NOT_FOUND;
        }
    }

    dprintf(ALWAYS, "lkboot: FIT %s kernel %u ramdisk %u\n",
            LKBOOT_KERNEL_PART, fit.kernel.size, fit.ramdisk.size);
    return NO_ERROR;
}

static status_t load_blob(const struct fit_blob *b, void *dst, size_t len) {
    if (!b->size || b->size > len) {
        return ERR_TOO_BIG;
    }
    if (b->external) {
        return part_read(b->pos, dst, b->size);
    }
    memcpy(dst, b->embedded, b->size);
    return NO_ERROR;
}

extern char _start[];

static size_t kernel_load_cap(size_t max) {
    uintptr_t lk = (uintptr_t)_start;

    if (LKBOOT_KERNEL_PHYS < lk) {
        size_t gap = (size_t)(lk - LKBOOT_KERNEL_PHYS);
        if (max > gap) {
            max = gap;
        }
    }
    return max;
}

status_t firmware_kernel_size(size_t *out_size) {
    size_t cap;
    status_t err;

    if (!out_size) {
        return ERR_NOT_FOUND;
    }
    err = load_fit();
    if (err != NO_ERROR) {
        return err;
    }
    cap = kernel_load_cap(LKBOOT_KERNEL_MAX);
    if (fit.kernel.size == 0 || fit.kernel.size > cap) {
        dprintf(CRITICAL, "lkboot: kernel size %u (max %zu)\n",
                fit.kernel.size, cap);
        return ERR_TOO_BIG;
    }
    *out_size = fit.kernel.size;
    return NO_ERROR;
}

status_t firmware_ramdisk_size(size_t *out_size) {
    if (!out_size || load_fit() != NO_ERROR) {
        return ERR_NOT_FOUND;
    }
    if (fit.ramdisk.size == 0 || fit.ramdisk.size > LKBOOT_RAMDISK_MAX) {
        return ERR_NOT_FOUND;
    }
    *out_size = fit.ramdisk.size;
    return NO_ERROR;
}

status_t firmware_load_kernel(void *dst, size_t len) {
    if (load_fit() != NO_ERROR) {
        return ERR_NOT_FOUND;
    }
    return load_blob(&fit.kernel, dst, len);
}

status_t firmware_load_ramdisk(void *dst, size_t len) {
    if (load_fit() != NO_ERROR || fit.ramdisk.size == 0) {
        return ERR_NOT_FOUND;
    }
    return load_blob(&fit.ramdisk, dst, len);
}

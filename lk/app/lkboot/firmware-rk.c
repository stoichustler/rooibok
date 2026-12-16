/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * Rockchip payload source: GPT on eMMC. Slot names come from
 * LKBOOT_KERNEL_PART / LKBOOT_RAMDISK_PART (see platform/lkboot.h).
 */
#include "firmware.h"

#include <lk/debug.h>
#include <lk/err.h>
#include <platform/lkboot.h>
#include <platform/mmc.h>
#include <stdint.h>
#include <string.h>

#define SECTOR_SIZE 512
#define GPT_ENTRIES_LBA 2
#define GPT_ENTRY_SIZE  128
#define GPT_NAME_LEN    36

#define ARM64_IMAGE_MAGIC  0x644d5241u /* "ARM\x64" */
#define ZBI_TYPE_CONTAINER 0x544f4f42u /* "BOOT" */

/* Fallback if GPT has no named slots (same LBAs as parameter_gpt.txt). */
#define KERNEL_LBA_DEFAULT  0x8000u
#define KERNEL_SECTORS_DEFAULT  0x40000u /* 128 MiB */
#define RAMDISK_LBA_DEFAULT 0x48000u
#define RAMDISK_SECTORS_DEFAULT 0x8000u /* 16 MiB */

struct gpt_slot {
    uint32_t lba;
    uint32_t sectors;
    bool found;
};

static struct {
    bool probed;
    struct gpt_slot kernel;
    struct gpt_slot ramdisk;
} gpt;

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

static status_t gpt_probe(void) {
    uint8_t entries[SECTOR_SIZE * 2];
    status_t err;

    if (gpt.probed) {
        return (gpt.kernel.found || gpt.ramdisk.found) ? NO_ERROR : ERR_NOT_FOUND;
    }
    gpt.probed = true;
    gpt.kernel.lba = KERNEL_LBA_DEFAULT;
    gpt.kernel.sectors = KERNEL_SECTORS_DEFAULT;
    gpt.ramdisk.lba = RAMDISK_LBA_DEFAULT;
    gpt.ramdisk.sectors = RAMDISK_SECTORS_DEFAULT;

    err = rk_mmc_init();
    if (err != NO_ERROR) {
        dprintf(INFO, "lkboot: mmc init failed, using default LBAs\n");
        gpt.kernel.found = true;
        gpt.ramdisk.found = true;
        return NO_ERROR;
    }

    err = rk_mmc_read(GPT_ENTRIES_LBA, entries, 2);
    if (err != NO_ERROR) {
        dprintf(INFO, "lkboot: GPT read failed, using default LBAs\n");
        gpt.kernel.found = true;
        gpt.ramdisk.found = true;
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
        if (strcmp(name, LKBOOT_KERNEL_PART) == 0) {
            gpt.kernel.lba = (uint32_t)start;
            gpt.kernel.sectors = (uint32_t)(end - start + 1);
            gpt.kernel.found = true;
        } else if (strcmp(name, LKBOOT_RAMDISK_PART) == 0) {
            gpt.ramdisk.lba = (uint32_t)start;
            gpt.ramdisk.sectors = (uint32_t)(end - start + 1);
            gpt.ramdisk.found = true;
        }
    }

    if (!gpt.kernel.found) {
        gpt.kernel.found = true;
    }
    return NO_ERROR;
}

extern char _start[];

/* Kernel is loaded at LKBOOT_KERNEL_PHYS; LK sits at _start (0xa00000). */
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

/* boot-shim is padded to KERNEL_ALIGN; combo is shim + BOOTDATA container. */
#define ARM64_IMAGE_PACKED  0x10000u

static status_t peek_combo_size(const struct gpt_slot *slot, size_t max,
                                uint64_t *out_size) {
    uint8_t hdr[SECTOR_SIZE];
    uint32_t bd_type;
    uint32_t bd_len;
    uint64_t image_size;
    uint32_t lba = slot->lba + (ARM64_IMAGE_PACKED / SECTOR_SIZE);
    status_t err;

    err = rk_mmc_read(lba, hdr, 1);
    if (err != NO_ERROR) {
        return err;
    }
    memcpy(&bd_type, hdr, sizeof(bd_type));
    memcpy(&bd_len, hdr + 4, sizeof(bd_len));
    if (bd_type != ZBI_TYPE_CONTAINER) {
        *out_size = ARM64_IMAGE_PACKED;
        return NO_ERROR;
    }
    image_size = (uint64_t)ARM64_IMAGE_PACKED + 32u + ((uint64_t)(bd_len + 7u) & ~7u);
    if (image_size == 0 || image_size > max) {
        return ERR_TOO_BIG;
    }
    *out_size = image_size;
    return NO_ERROR;
}

static status_t peek_payload_size(const char *what, const struct gpt_slot *slot,
                                  size_t max, size_t *out_size) {
    uint8_t sec[SECTOR_SIZE];
    uint32_t arm64_magic;
    uint32_t zbi_type;
    uint32_t zbi_len;
    uint64_t image_size;
    status_t err;

    err = rk_mmc_read(slot->lba, sec, 1);
    if (err != NO_ERROR) {
        dprintf(CRITICAL, "lkboot: mmc read %s lba 0x%x failed %d\n",
                what, slot->lba, err);
        return err;
    }

    memcpy(&arm64_magic, sec + 0x38, sizeof(arm64_magic));
    if (arm64_magic == ARM64_IMAGE_MAGIC) {
        memcpy(&image_size, sec + 16, sizeof(image_size));
        if (image_size == 0) {
            err = peek_combo_size(slot, max, &image_size);
            if (err != NO_ERROR) {
                dprintf(CRITICAL, "lkboot: %s combo size failed %d (max %zu)\n",
                        what, err, max);
                return err;
            }
        }
        if (image_size == 0 || image_size > max) {
            return ERR_TOO_BIG;
        }
        *out_size = (size_t)image_size;
        return NO_ERROR;
    }

    memcpy(&zbi_type, sec, sizeof(zbi_type));
    memcpy(&zbi_len, sec + 4, sizeof(zbi_len));
    if (zbi_type == ZBI_TYPE_CONTAINER) {
        image_size = 32u + ((uint64_t)(zbi_len + 7u) & ~7u);
        if (image_size < 32 || image_size > max) {
            dprintf(CRITICAL, "lkboot: %s ZBI size %llu (max %zu)\n",
                    what, (unsigned long long)image_size, max);
            return ERR_TOO_BIG;
        }
        *out_size = (size_t)image_size;
        return NO_ERROR;
    }

    return ERR_NOT_FOUND;
}

static status_t load_slot(const struct gpt_slot *slot, void *dst, size_t len) {
    size_t sectors;

    if (!dst || len == 0) {
        return ERR_INVALID_ARGS;
    }
    sectors = (len + SECTOR_SIZE - 1) / SECTOR_SIZE;
    if (slot->sectors && sectors > slot->sectors) {
        sectors = slot->sectors;
    }
    return rk_mmc_read(slot->lba, dst, sectors);
}

status_t firmware_kernel_size(size_t *out_size) {
    if (gpt_probe() != NO_ERROR || !out_size) {
        return ERR_NOT_FOUND;
    }
    return peek_payload_size(LKBOOT_KERNEL_PART, &gpt.kernel,
                             kernel_load_cap(LKBOOT_KERNEL_MAX), out_size);
}

status_t firmware_ramdisk_size(size_t *out_size) {
    if (gpt_probe() != NO_ERROR || !out_size) {
        return ERR_NOT_FOUND;
    }
    return peek_payload_size(LKBOOT_RAMDISK_PART, &gpt.ramdisk, LKBOOT_RAMDISK_MAX, out_size);
}

status_t firmware_load_kernel(void *dst, size_t len) {
    if (gpt_probe() != NO_ERROR) {
        return ERR_NOT_FOUND;
    }
    return load_slot(&gpt.kernel, dst, len);
}

status_t firmware_load_ramdisk(void *dst, size_t len) {
    if (gpt_probe() != NO_ERROR) {
        return ERR_NOT_FOUND;
    }
    return load_slot(&gpt.ramdisk, dst, len);
}

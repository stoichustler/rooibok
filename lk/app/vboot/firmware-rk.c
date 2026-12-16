/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * [20261214] GPT on eMMC. lkboot firmware-rk.c only reads 2 GPT sectors
 * (4 entries). clout would sit after kernel/ramdisk/fvm, so scan 128.
 */
#include "firmware.h"

#include <lk/debug.h>
#include <lk/err.h>
#include <platform/mmc.h>
#include <stdint.h>
#include <string.h>

#define SECTOR_SIZE         512
#define GPT_HEADER_LBA      1
#define GPT_ENTRIES_LBA     2
#define GPT_ENTRY_SIZE      128
#define GPT_NAME_LEN        36
#define GPT_MAX_ENTRIES     128
#define GPT_READ_SECTORS    2

static uint8_t gpt_sec[SECTOR_SIZE * GPT_READ_SECTORS];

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

status_t firmware_part_find(const char *name, uint32_t *out_lba,
                            uint32_t *out_sectors) {
    uint32_t entry_lba = GPT_ENTRIES_LBA;
    uint32_t nent = GPT_MAX_ENTRIES;
    status_t err;
    uint32_t i;

    if (!name || !out_lba || !out_sectors) {
        return ERR_INVALID_ARGS;
    }

    err = rk_mmc_init();
    if (err != NO_ERROR) {
        dprintf(CRITICAL, "vboot: mmc init failed %d\n", err);
        return err;
    }

    err = rk_mmc_read(GPT_HEADER_LBA, gpt_sec, 1);
    if (err == NO_ERROR && memcmp(gpt_sec, "EFI PART", 8) == 0) {
        uint64_t elba;
        uint32_t num;

        memcpy(&elba, gpt_sec + 72, sizeof(elba));
        memcpy(&num, gpt_sec + 80, sizeof(num));
        if (elba > 0 && elba < 0x10000u) {
            entry_lba = (uint32_t)elba;
        }
        if (num > 0 && num < nent) {
            nent = num;
        }
    }

    for (i = 0; i < nent; i++) {
        const uint8_t *e;
        uint64_t start, end;
        char pname[GPT_NAME_LEN + 1];
        uint32_t slot = i % (SECTOR_SIZE * GPT_READ_SECTORS / GPT_ENTRY_SIZE);

        if (slot == 0) {
            uint32_t lba = entry_lba + (i * GPT_ENTRY_SIZE) / SECTOR_SIZE;
            err = rk_mmc_read(lba, gpt_sec, GPT_READ_SECTORS);
            if (err != NO_ERROR) {
                dprintf(CRITICAL, "vboot: GPT read lba 0x%x failed %d\n", lba, err);
                return err;
            }
        }

        e = gpt_sec + slot * GPT_ENTRY_SIZE;
        memcpy(&start, e + 32, sizeof(start));
        memcpy(&end, e + 40, sizeof(end));
        utf16le_to_ascii((const uint16_t *)(e + 56), pname, sizeof(pname));
        if (pname[0] == 0 || end < start) {
            continue;
        }
        dprintf(INFO, "vboot: gpt %s lba 0x%x\n", pname, (uint32_t)start);
        if (strcmp(pname, name) == 0) {
            *out_lba = (uint32_t)start;
            *out_sectors = (uint32_t)(end - start + 1);
            return NO_ERROR;
        }
    }

    dprintf(CRITICAL, "vboot: GPT has no '%s' partition\n", name);
    return ERR_NOT_FOUND;
}

status_t firmware_read(uint32_t lba, uint32_t sectors, uint64_t off, void *dst,
                       size_t len) {
    uint8_t sec[SECTOR_SIZE];
    uint8_t *out = dst;
    uint64_t part_bytes = (uint64_t)sectors * SECTOR_SIZE;
    status_t err;

    if (!dst || len == 0) {
        return ERR_INVALID_ARGS;
    }
    if (sectors == 0 || off >= part_bytes || len > part_bytes - off) {
        return ERR_TOO_BIG;
    }

    while (len) {
        uint32_t slba = lba + (uint32_t)(off / SECTOR_SIZE);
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

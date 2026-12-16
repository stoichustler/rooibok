/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 */
#include "firmware.h"

#include <lk/debug.h>
#include <lk/err.h>

status_t firmware_part_find(const char *name, uint32_t *lba, uint32_t *sectors) {
    (void)name;
    (void)lba;
    (void)sectors;
    /* [20261214] QEMU fw_cfg has kernel+initrd, not a FIT. RK GPT first. */
    dprintf(CRITICAL, "vboot: FIT load is not supported on QEMU fw_cfg yet\n");
    return ERR_NOT_SUPPORTED;
}

status_t firmware_read(uint32_t lba, uint32_t sectors, uint64_t off, void *dst,
                       size_t len) {
    (void)lba;
    (void)sectors;
    (void)off;
    (void)dst;
    (void)len;
    return ERR_NOT_SUPPORTED;
}

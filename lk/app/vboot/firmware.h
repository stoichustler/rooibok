/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <lk/compiler.h>
#include <sys/types.h>

__BEGIN_CDECLS

#ifndef VBOOT_FIT_PART
#define VBOOT_FIT_PART "clout"
#endif

status_t firmware_part_find(const char *name, uint32_t *lba, uint32_t *sectors);
status_t firmware_read(uint32_t lba, uint32_t sectors, uint64_t off, void *dst,
                       size_t len);

__END_CDECLS

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

status_t rk_mmc_init(void);
status_t rk_mmc_read(uint32_t lba, void *dst, size_t count);

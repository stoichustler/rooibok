/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * Khadas Edge 2 MCU on i2c2 addr 0x18. See mcu.c.
 */
#pragma once

#include <stdint.h>
#include <sys/types.h>

void kedge2_mcu_rstctrl_float(void);
status_t kedge2_mcu_init(void);
status_t kedge2_mcu_reg_read(uint8_t reg, uint8_t *val);
status_t kedge2_mcu_reg_write(uint8_t reg, uint8_t val);

/*
 * Copyright (c) 2015-2024, Arm Limited and Contributors. All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Stub auth module. Neutron QEMU/RK builds with TRUSTED_BOARD_BOOT=0;
 * BL1 still calls these.
 */

#ifndef AUTH_MOD_H
#define AUTH_MOD_H

#include <stddef.h>

static inline void auth_mod_init(void)
{
}

static inline int auth_mod_get_parent_id(unsigned int img_id, unsigned int *parent)
{
	(void)img_id;
	(void)parent;
	return 1;
}

static inline int auth_mod_verify_img(unsigned int img_id, void *img_ptr,
				      unsigned int img_len)
{
	(void)img_id;
	(void)img_ptr;
	(void)img_len;
	return 0;
}

#endif /* AUTH_MOD_H */

/*
 * Copyright (c) 2021-2024, Arm Limited and Contributors. All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Minimal FWU metadata types. Neutron does not build PSA FWU; platform.h
 * still names struct fwu_metadata.
 */

#ifndef FWU_METADATA_H
#define FWU_METADATA_H

#include <stdint.h>
#include <tools_share/uuid.h>

#ifndef NR_OF_IMAGES_IN_FW_BANK
#define NR_OF_IMAGES_IN_FW_BANK		1
#endif

struct fwu_image_bank_info {
	uuid_t img_uuid;
	uint32_t accepted;
	uint32_t reserved;
} __packed;

struct fwu_image_entry {
	uuid_t img_type_uuid;
	uuid_t location_uuid;
	struct fwu_image_bank_info img_bank_info[2];
} __packed;

struct fwu_fw_store_desc {
	uint8_t num_banks;
	uint8_t reserved;
	uint16_t num_images;
	uint16_t img_entry_size;
	uint16_t bank_info_entry_size;
	struct fwu_image_entry img_entry[NR_OF_IMAGES_IN_FW_BANK];
} __packed;

struct fwu_metadata {
	uint32_t crc_32;
	uint32_t version;
	uint32_t active_index;
	uint32_t previous_active_index;
	struct fwu_fw_store_desc fw_desc;
} __packed;

#endif /* FWU_METADATA_H */

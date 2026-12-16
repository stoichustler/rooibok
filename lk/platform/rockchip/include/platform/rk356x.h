/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * RK3566 / Radxa ZERO 3W. Numbers from u-boot-zero3w:
 *   arch/arm/dts/rk3568.dtsi, rk3568-u-boot.dtsi, rk3566-radxa-zero3.dts
 *   include/configs/rk3568_common.h
 */
#pragma once

#ifndef MEMORY_BASE_PHYS
#define MEMORY_BASE_PHYS     0x00200000UL
#endif
#ifndef MEMORY_APERTURE_SIZE
#define MEMORY_APERTURE_SIZE 0x3fe00000UL
#endif

#define PERIPHERAL_BASE_PHYS 0xf0000000UL
#define PERIPHERAL_BASE_SIZE 0x10000000UL
#define PERIPHERAL_BASE_VIRT (KERNEL_BASE + PERIPHERAL_BASE_PHYS)

/* uart2 @ fe660000, GIC_SPI 118, 1.5 Mbps (SPL/U-Boot leave baud). */
#define UART2_BASE_PHYS 0xfe660000UL
#define UART2_BASE      (KERNEL_BASE + UART2_BASE_PHYS)
#define UART2_IRQ       (32 + 118)

#define GICD_BASE_PHYS 0xfd400000UL
#define GICR_BASE_PHYS 0xfd460000UL
#define GICC_BASE_PHYS 0xfd800000UL
#define GICD_SIZE      0x10000UL
#define GICR_SIZE      (0x20000UL * 8)

/* sdhci @ fe310000 (dwcmshc). */
#define EMMC_BASE_PHYS 0xfe310000UL
#define EMMC_BASE      (KERNEL_BASE + EMMC_BASE_PHYS)

#define ARM_GENERIC_TIMER_VIRTUAL_INT  27
#define ARM_GENERIC_TIMER_PHYSICAL_INT 30
#define COUNTER_FREQUENCY              24000000

/* PMUGRF OS_REG0. Same as u-boot-kedge2 ROCKCHIP_BOOT_MODE_REG for RK3568. */
#define RK_BOOT_MODE_REG_PHYS 0xfdc20200UL

#define MAX_INT 256

/*
 * HEE combo is ~65 MiB (shim + zircon + bootfs). U-Boot kernel_addr_r
 * 0x00280000 sits under LK at 0x00a00000, so load the Image above LK.
 */
#ifndef LKBOOT_KERNEL_PHYS
#define LKBOOT_KERNEL_PHYS  0x04000000UL
#endif
#ifndef LKBOOT_KERNEL_MAX
#define LKBOOT_KERNEL_MAX   0x08000000UL
#endif
#ifndef LKBOOT_RAMDISK_PHYS
#define LKBOOT_RAMDISK_PHYS 0x0a200000UL
#endif
#ifndef LKBOOT_RAMDISK_MAX
#define LKBOOT_RAMDISK_MAX  0x08000000UL
#endif
#ifndef LKBOOT_DTB_MAX
#define LKBOOT_DTB_MAX      0x00010000UL
#endif

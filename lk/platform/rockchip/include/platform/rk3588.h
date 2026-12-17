/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * RK3588S / Khadas Edge 2. Numbers from u-boot-kedge2:
 *   arch/arm/dts/rk3588s.dtsi, rk3588-u-boot.dtsi, kedge2.dts
 *   include/configs/rk3588_common.h
 */
#pragma once

/* TFA TZRAM is [0, 1MiB). Skip 2MiB like RK356x.
 * Guest vboot overrides these to uos-reserved / aibox-reserved. */
#ifndef MEMORY_BASE_PHYS
#define MEMORY_BASE_PHYS     0x00200000UL
#endif
#ifndef MEMORY_APERTURE_SIZE
#define MEMORY_APERTURE_SIZE 0x3fe00000UL
#endif

#define PERIPHERAL_BASE_PHYS 0xf0000000UL
#define PERIPHERAL_BASE_SIZE 0x10000000UL
#define PERIPHERAL_BASE_VIRT (KERNEL_BASE + PERIPHERAL_BASE_PHYS)

/* uart2 @ feb50000, GIC_SPI 333, 1.5 Mbps (SPL/U-Boot leave baud). */
#define UART2_BASE_PHYS 0xfeb50000UL
#define UART2_BASE      (KERNEL_BASE + UART2_BASE_PHYS)
#define UART2_IRQ       (32 + 333)

#define GICD_BASE_PHYS 0xfe600000UL
#define GICR_BASE_PHYS 0xfe680000UL
#define GICC_BASE_PHYS 0xfe600000UL
#define GICD_SIZE      0x10000UL
#define GICR_SIZE      (0x20000UL * 8)

/* sdhci @ fe2e0000 (dwcmshc). */
#define EMMC_BASE_PHYS 0xfe2e0000UL
#define EMMC_BASE      (KERNEL_BASE + EMMC_BASE_PHYS)

#define ARM_GENERIC_TIMER_VIRTUAL_INT  27
#define ARM_GENERIC_TIMER_PHYSICAL_INT 30
#define COUNTER_FREQUENCY              24000000

/* PMU0GRF OS_REG. Same as u-boot-kedge2 ROCKCHIP_BOOT_MODE_REG for RK3588. */
#define RK_BOOT_MODE_REG_PHYS 0xfd588080UL

#define MAX_INT 512

/*
 * Same as rk356x: combo is tens of MiB, so do not load under LK at 0x00a00000.
 * U-Boot kernel_addr_r 0x00400000 would overlap LK.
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

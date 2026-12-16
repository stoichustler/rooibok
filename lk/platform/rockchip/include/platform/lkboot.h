#pragma once

#include <platform/rockchip.h>

/*
 * GPT partition names. Override at build time, e.g.
 *   make lk PLAT=rk3566 LKBOOT_KERNEL_PART=boot
 */
#ifndef LKBOOT_KERNEL_PART
#define LKBOOT_KERNEL_PART "kernel"
#endif
#ifndef LKBOOT_RAMDISK_PART
#define LKBOOT_RAMDISK_PART "ramdisk"
#endif

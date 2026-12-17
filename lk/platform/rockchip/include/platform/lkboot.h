#pragma once

#include <platform/rockchip.h>

/*
 * GPT FIT slot for host lkboot. Override at build time, e.g.
 *   make lk BOARD=kedge2 LKBOOT_KERNEL_PART=rooibok
 */
#ifndef LKBOOT_KERNEL_PART
#define LKBOOT_KERNEL_PART "rooibok"
#endif
#ifndef LKBOOT_RAMDISK_PART
#define LKBOOT_RAMDISK_PART "ramdisk"
#endif

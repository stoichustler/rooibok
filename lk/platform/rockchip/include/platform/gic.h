#pragma once

#include <platform/rockchip.h>

#define GIC_VERSION  3
#define GICBASE(n)   (KERNEL_BASE + GICD_BASE_PHYS)
#define GICD_OFFSET  0
#define GICR_OFFSET  (GICR_BASE_PHYS - GICD_BASE_PHYS)
#define GICC_OFFSET  (GICC_BASE_PHYS - GICD_BASE_PHYS)

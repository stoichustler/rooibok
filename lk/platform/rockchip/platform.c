/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 */
#include <platform/rockchip.h>

#include <arch/arm64.h>
#include <dev/interrupt/arm_gic.h>
#include <dev/power/psci.h>
#include <dev/timer/arm_generic.h>
#include <dev/uart/dwc8250.h>
#include <lk/reg.h>
#if WITH_KERNEL_VM
#include <kernel/vm.h>
#endif
#include <lib/fdtwalk.h>
#include <libfdt.h>
#include <lk/debug.h>
#include <lk/err.h>
#include <lk/init.h>
#include <platform.h>
#include <stdint.h>
#include <string.h>

#include <platform/mmc.h>

extern const uint8_t rk_dtb[];
extern const uint8_t rk_dtb_end[];

#ifdef RK_BOARD_KEDGE2
#include <platform/kedge2-mcu.h>
#endif

#if WITH_KERNEL_VM
static pmm_arena_t ram_arena = {
    .name = "sdram",
    .base = MEMORY_BASE_PHYS,
    .size = MEMORY_APERTURE_SIZE,
    .flags = PMM_ARENA_FLAG_KMAP,
};

struct mmu_initial_mapping mmu_initial_mappings[] = {
    {
        .phys = MEMORY_BASE_PHYS,
        .virt = KERNEL_BASE + MEMORY_BASE_PHYS,
        .size = MEMORY_APERTURE_SIZE,
        .flags = 0,
        .name = "memory",
    },
    {
        .phys = PERIPHERAL_BASE_PHYS,
        .virt = PERIPHERAL_BASE_VIRT,
        .size = PERIPHERAL_BASE_SIZE,
        .flags = MMU_INITIAL_MAPPING_FLAG_DEVICE,
        .name = "peripherals",
    },
    {0},
};
#endif

static uint8_t fdt_buf[LKBOOT_DTB_MAX] __ALIGNED(8);
static const void *fdt;

extern uint64_t arm64_boot_args[4];

const void *get_fdt(void) {
    return fdt;
}

void platform_early_init(void) {
#ifndef VBOOT_AUTORUN
    const struct dwc8250_config uart_config = {
        .base = UART2_BASE,
        .irq = UART2_IRQ,
        .flag = DWC8250_FLAG_DEBUG_UART,
        .reg_style = DWC8250_REG_32,
    };

    /* Guest vboot has no UART2 map; HEE owns the console. */
    dwc8250_init_early(0, &uart_config);
#endif
    arm_generic_timer_init(ARM_GENERIC_TIMER_VIRTUAL_INT, COUNTER_FREQUENCY);

    {
        size_t n = (size_t)(rk_dtb_end - rk_dtb);

        if (n > sizeof(fdt_buf)) {
            n = sizeof(fdt_buf);
        }
        memcpy(fdt_buf, rk_dtb, n);
        fdt = fdt_buf;
        dprintf(ALWAYS, "lkboot: using embedded dtb (%zu bytes)\n", n);
    }

#if WITH_KERNEL_VM
    pmm_add_arena(&ram_arena);
#endif
}

void platform_postvm_init(uint level) {
    (void)level;
    arm_gic_init();
}

LK_INIT_HOOK(platform_postvm_init, platform_postvm_init, LK_INIT_LEVEL_VM);

void platform_init(void) {
#ifndef VBOOT_AUTORUN
    dwc8250_init(0);
    if (rk_mmc_init() != NO_ERROR) {
        dprintf(INFO, "rockchip: eMMC not ready (SPL may not have left it on)\n");
    }
#endif
#if WITH_SMP
    if (fdt) {
        fdtwalk_setup_cpus_arm(fdt);
    }
#endif
}

void platform_halt(platform_halt_action suggested_action, platform_halt_reason reason) {
#ifdef RK_BOARD_KEDGE2
    if (suggested_action == HALT_ACTION_REBOOT) {
        kedge2_mcu_rstctrl_float();
    }
#endif
    platform_halt_default(suggested_action, reason, &psci_system_reset, &psci_system_off);
}

#if WITH_LIB_CONSOLE
#include <lk/console_cmd.h>
#include <stdio.h>

/* u-boot-kedge2 cmd/boot.c do_reboot_brom */
#define BOOT_BROM_DOWNLOAD 0xEF08A53Cu

static void uart_drain(void) {
    /* LSR is register 5, 32-bit stride. TEMT = tx shifter empty. */
    volatile uint32_t *lsr = (volatile uint32_t *)(UART2_BASE + 0x14);
    int i;

    for (i = 0; i < 100000; i++) {
        if (*lsr & (1u << 6)) {
            break;
        }
    }
}

static int cmd_rbrom(int argc, const console_cmd_args *argv) {
    volatile uint32_t *boot_mode;

    (void)argc;
    (void)argv;
    dprintf(ALWAYS, "BOOT_BROM_DOWNLOAD @ 0x%lx\n",
            (unsigned long)RK_BOOT_MODE_REG_PHYS);
    uart_drain();
    /* Same virt formula as UART2_BASE: KERNEL_BASE + phys. */
    boot_mode = (volatile uint32_t *)(KERNEL_BASE + RK_BOOT_MODE_REG_PHYS);
    mmio_write32(boot_mode, BOOT_BROM_DOWNLOAD);
    __asm__ volatile("dsb sy" ::: "memory");
    uart_drain();
#ifdef RK_BOARD_KEDGE2
    kedge2_mcu_rstctrl_float();
#endif
    /* TF-A copies the flag and disables NPOR, then CRU first reset. */
    psci_system_reset();
    return 0;
}

STATIC_COMMAND_START
STATIC_COMMAND("rbrom", "reboot into Rockchip maskrom (BROM download)", &cmd_rbrom)
STATIC_COMMAND_END(rbrom);
#endif

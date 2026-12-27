/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * Khadas Edge 2 MCU. Numbers from u-boot-kedge2:
 *   gpio set 130              GPIO4_A2 vcc 5v
 *   i2c2 addr 0x18 REG_FAN_CTRL 0x8A  (0 = off, 1..100 = speed)
 * REG_FAN_TEST 0x96 is a short self-test; do not use it for on/off.
 */
#include <platform/rockchip.h>
#include <platform/kedge2-mcu.h>

#include <lk/console_cmd.h>
#include <lk/debug.h>
#include <lk/err.h>
#include <lk/init.h>
#include <lk/reg.h>
#include <platform/time.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#define CRU_BASE_PHYS        0xfd7c0000UL
#define PHP_CRU_BASE_PHYS    0xfd7c8000UL
#define PMU1CRU_BASE_PHYS    0xfd7f0000UL
#define PMU2_IOC_BASE_PHYS   0xfd5f4000UL
#define BUS_IOC_BASE_PHYS    0xfd5f8000UL
#define I2C2_BASE_PHYS       0xfeaa0000UL
#define GPIO0_BASE_PHYS      0xfd8a0000UL
#define GPIO4_BASE_PHYS      0xfec50000UL

#define CRU_BASE       (KERNEL_BASE + CRU_BASE_PHYS)
#define PHP_CRU_BASE   (KERNEL_BASE + PHP_CRU_BASE_PHYS)
#define PMU1CRU_BASE   (KERNEL_BASE + PMU1CRU_BASE_PHYS)
#define PMU2_IOC_BASE  (KERNEL_BASE + PMU2_IOC_BASE_PHYS)
#define BUS_IOC_BASE   (KERNEL_BASE + BUS_IOC_BASE_PHYS)
#define I2C2_BASE      (KERNEL_BASE + I2C2_BASE_PHYS)
#define GPIO0_BASE     (KERNEL_BASE + GPIO0_BASE_PHYS)
#define GPIO4_BASE     (KERNEL_BASE + GPIO4_BASE_PHYS)

#define CRU_CLKSEL_CON(n)  (CRU_BASE + 0x300u + (n) * 4u)
#define CRU_CLKGATE_CON(n) (CRU_BASE + 0x800u + (n) * 4u)
#define CRU_SOFTRST_CON(n) (CRU_BASE + 0xa00u + (n) * 4u)
#define PHP_CLKGATE_CON(n) (PHP_CRU_BASE + 0x800u + (n) * 4u)
#define PHP_SOFTRST_CON(n) (PHP_CRU_BASE + 0xa00u + (n) * 4u)

#define I2C_CON      0x00
#define I2C_CLKDIV   0x04
#define I2C_MRXADDR  0x08
#define I2C_MRXRADDR 0x0c
#define I2C_MTXCNT   0x10
#define I2C_MRXCNT   0x14
#define I2C_IEN      0x18
#define I2C_IPD      0x1c
#define I2C_TXDATA0  0x100
#define I2C_RXDATA0  0x200
#define I2C_CON1     0x228

#define I2C_CON_EN        (1u << 0)
#define I2C_CON_MOD_TX    (0u << 1)
#define I2C_CON_MOD_TRX   (1u << 1)
#define I2C_CON_START     (1u << 3)
#define I2C_CON_STOP      (1u << 4)
#define I2C_CON_LASTACK   (1u << 5)
#define I2C_CON_ACTACK    (1u << 6)
/* u-boot-kedge2 drivers/i2c/rk_i2c.c rk_i2c_adapter_clk 100kHz. */
#define I2C_CON_SDA_CFG   (1u << 8)
#define I2C_CON_STA_CFG   (1u << 12)

#define I2C_MBTFIEN       (1u << 2)
#define I2C_MBRFIEN       (1u << 3)
#define I2C_STARTIEN      (1u << 4)
#define I2C_STOPIEN       (1u << 5)
#define I2C_NAKRCVIEN     (1u << 6)

#define I2C_MBTFIPD       (1u << 2)
#define I2C_MBRFIPD       (1u << 3)
#define I2C_STARTIPD      (1u << 4)
#define I2C_STOPIPD       (1u << 5)
#define I2C_NAKRCVIPD     (1u << 6)
#define I2C_IPD_ALL       0x7fu

#define MCU_I2C_ADDR      0x18u
#define MCU_REG_FAN_CTRL  0x8Au
#define MCU_FAN_ON        100u
#define MCU_FAN_OFF       0u

#define I2C_TIMEOUT_MS    100u
#define I2C_SCL_HZ        100000u
#define I2C_PCLK_HZ       200000000u

static uint32_t i2c_cfg;

static void rk_hiword(uintptr_t reg, unsigned bit, unsigned val) {
    mmio_write32((volatile uint32_t *)reg, (1u << (bit + 16)) | ((val & 1u) << bit));
}

static void rk_iomux4(uintptr_t reg, unsigned bit, unsigned mux) {
    mmio_write32((volatile uint32_t *)reg, (0xfu << (bit + 16)) | ((mux & 0xfu) << bit));
}

static uint32_t i2c_read(unsigned off) {
    return mmio_read32((volatile uint32_t *)(I2C2_BASE + off));
}

static void i2c_write(unsigned off, uint32_t val) {
    mmio_write32((volatile uint32_t *)(I2C2_BASE + off), val);
}

static status_t i2c_wait_ipd(uint32_t bit) {
    lk_time_t start = current_time();

    while (1) {
        uint32_t ipd = i2c_read(I2C_IPD);

        if (ipd & I2C_NAKRCVIPD) {
            i2c_write(I2C_IPD, I2C_NAKRCVIPD);
            return ERR_IO;
        }
        if (ipd & bit) {
            i2c_write(I2C_IPD, bit);
            return NO_ERROR;
        }
        if (current_time() - start > I2C_TIMEOUT_MS) {
            return ERR_TIMED_OUT;
        }
        spin(1);
    }
}

static void i2c2_hw_init(void) {
    unsigned div, divh, divl;

    /* [20261215] GPIO0_B7/C0 are I2C2m0. Ungate PCLK/DBCLK GPIO0 or pads NAK. */
    mmio_write32((volatile uint32_t *)(PMU1CRU_BASE + 0x814u), 0x00600000u);
    mmio_write32((volatile uint32_t *)(PMU1CRU_BASE + 0xa14u), 0x00600000u);

    /* CLK_I2C2 = 200 MHz (clksel_con38 bit 7 = 0). */
    rk_hiword(CRU_CLKSEL_CON(38), 7, 0);
    /* Ungate PCLK_I2C2 and CLK_I2C2. */
    rk_hiword(CRU_CLKGATE_CON(10), 9, 0);
    rk_hiword(CRU_CLKGATE_CON(11), 1, 0);
    /* Deassert SRST_P_I2C2 / SRST_I2C2. */
    rk_hiword(CRU_SOFTRST_CON(10), 9, 0);
    rk_hiword(CRU_SOFTRST_CON(11), 1, 0);

    /*
     * i2c2m0: GPIO0_B7 SCL / GPIO0_C0 SDA, mux 9.
     * Bank 0 pins PB4–PD7: PMU2_IOC func 8, BUS_IOC real mux.
     */
    rk_iomux4(PMU2_IOC_BASE + 0x00, 12, 8); /* GPIO0_B7 */
    rk_iomux4(BUS_IOC_BASE + 0x0c, 12, 9);
    rk_iomux4(PMU2_IOC_BASE + 0x04, 0, 8);  /* GPIO0_C0 */
    rk_iomux4(BUS_IOC_BASE + 0x10, 0, 9);
    /* pcfg_pull_none_smt: PMU2_IOC SMT GPIO0_B7 / GPIO0_C0. */
    rk_hiword(PMU2_IOC_BASE + 0x40, 7, 1);
    rk_hiword(PMU2_IOC_BASE + 0x44, 0, 1);

    /* SCL = PCLK / (8 * (divl+1 + divh+1)). Same div as rk_i2c_adapter_clk. */
    div = (I2C_PCLK_HZ + I2C_SCL_HZ * 8u - 1u) / (I2C_SCL_HZ * 8u);
    if (div >= 2u) {
        div -= 2u;
    }
    divl = div / 2u;
    divh = div - divl;
    i2c_write(I2C_CLKDIV, (divl & 0xffffu) | ((divh & 0xffffu) << 16));
    i2c_cfg = I2C_CON_SDA_CFG | I2C_CON_STA_CFG | I2C_CON_ACTACK;
    i2c_write(I2C_CON1, 0);
}

static void gpio4_ungate(void) {
    /* Ungate PCLK_GPIO4 / DBCLK_GPIO4, deassert reset. */
    rk_hiword(CRU_CLKGATE_CON(17), 4, 0);
    rk_hiword(CRU_CLKGATE_CON(17), 5, 0);
    rk_hiword(CRU_SOFTRST_CON(17), 4, 0);
    rk_hiword(CRU_SOFTRST_CON(17), 5, 0);
}

static void gpio4_a2_vcc5v(void) {
    gpio4_ungate();

    /* GPIO4A_IOMUX_SEL_L: GPIO4_A2 bits 11:8 = GPIO. gpio set 130. */
    rk_iomux4(BUS_IOC_BASE + 0x80, 8, 0);
    mmio_write32((volatile uint32_t *)(GPIO4_BASE + 0x00), (1u << 2) | (1u << 18));
    mmio_write32((volatile uint32_t *)(GPIO4_BASE + 0x08), (1u << 2) | (1u << 18));
}

/*
 * AP6275P WL_REG_ON = GPIO0_C4. Guest rfkill probes after PCIe, so
 * PERST is released with REG_ON still low and ChipCommon BAR0 reads
 * 0xffff. Raise it here; T_PVPERL is 100 ms.
 * GPIO0 v2: pin 20 is bit 4 of the high half (DR 0x04 / DDR 0x0c).
 */
static void kedge2_wifi_reg_on(void) {
    mmio_write32((volatile uint32_t *)(PMU1CRU_BASE + 0x814u), 0x00600000u);
    mmio_write32((volatile uint32_t *)(PMU1CRU_BASE + 0xa14u), 0x00600000u);
    rk_iomux4(PMU2_IOC_BASE + 0x08, 0, 0);
    rk_iomux4(BUS_IOC_BASE + 0x14, 0, 0);
    mmio_write32((volatile uint32_t *)(GPIO0_BASE + 0x0c), (1u << 4) | (1u << 20));
    mmio_write32((volatile uint32_t *)(GPIO0_BASE + 0x04), (1u << 4) | (1u << 20));
    spin(100000);
    dprintf(INFO, "kedge2: WL_REG_ON GPIO0_C4 high\n");
}

/*
 * UOS has no CRU. Dummy clocks satisfy clk_get; a write to gated
 * pcie2x1l2 / combphy0 APB hangs the guest (T50 after prsnt/vpcie3v3).
 * Indices from linux-kedge2 clk-rk3588.c / rk3588-cru.h.
 */
static void kedge2_pcie_ungate(void) {
    /* GPIO3 PCLK/DBCLK + reset: PERST gpio3 RK_PD1. */
    rk_hiword(CRU_CLKGATE_CON(17), 2, 0);
    rk_hiword(CRU_CLKGATE_CON(17), 3, 0);
    rk_hiword(CRU_SOFTRST_CON(17), 2, 0);
    rk_hiword(CRU_SOFTRST_CON(17), 3, 0);

    /* PHP / PCIe roots. */
    rk_hiword(CRU_CLKGATE_CON(32), 0, 0); /* PCLK_PHP_ROOT */
    rk_hiword(CRU_CLKGATE_CON(32), 6, 0); /* ACLK_PCIE_ROOT */
    rk_hiword(CRU_CLKGATE_CON(32), 7, 0); /* ACLK_PHP_ROOT */
    rk_hiword(CRU_CLKGATE_CON(32), 8, 0); /* ACLK_PCIE_BRIDGE */
    rk_hiword(CRU_CLKGATE_CON(34), 7, 0); /* ACLK_MMU_PCIE */
    rk_hiword(CRU_CLKGATE_CON(34), 1, 0); /* CLK_PCIE_AUX0 */

    /* pcie2x1l2 clocks. */
    rk_hiword(CRU_CLKGATE_CON(33), 1, 0);  /* ACLK_PCIE_1L2_DBI */
    rk_hiword(CRU_CLKGATE_CON(33), 6, 0);  /* ACLK_PCIE_1L2_MSTR */
    rk_hiword(CRU_CLKGATE_CON(33), 11, 0); /* ACLK_PCIE_1L2_SLV */
    rk_hiword(CRU_CLKGATE_CON(34), 0, 0);  /* PCLK_PCIE_1L2 */
    rk_hiword(CRU_CLKGATE_CON(34), 5, 0);  /* CLK_PCIE_AUX4 */
    rk_hiword(CRU_CLKGATE_CON(38), 3, 0);  /* CLK_PIPEPHY0_PIPE_G */
    rk_hiword(CRU_CLKGATE_CON(38), 13, 0); /* CLK_PCIE1L2_PIPE */

    /* combphy0 ref from xin24m (guest dummy clk24mhz). */
    rk_hiword(CRU_CLKGATE_CON(77), 0, 0); /* CLK_REF_PIPE_PHY0_OSC_SRC */
    rk_hiword(CRU_CLKSEL_CON(177), 6, 0); /* CLK_REF_PIPE_PHY0 = osc */
    rk_hiword(PHP_CLKGATE_CON(0), 5, 0);  /* PCLK_PCIE_COMBO_PIPE_PHY0 */

    /* BIU + pcie2x1l2 + combphy0 out of reset. */
    rk_hiword(CRU_SOFTRST_CON(32), 5, 0); /* SRST_P_PHP_BIU */
    rk_hiword(CRU_SOFTRST_CON(32), 8, 0); /* SRST_A_PCIE_GRIDGE */
    rk_hiword(CRU_SOFTRST_CON(32), 9, 0); /* SRST_A_PHP_BIU */
    rk_hiword(CRU_SOFTRST_CON(32), 12, 0); /* SRST_A_PCIE_BIU */
    rk_hiword(CRU_SOFTRST_CON(33), 1, 0); /* SRST_PCIE4_POWER_UP */
    rk_hiword(CRU_SOFTRST_CON(34), 0, 0); /* SRST_P_PCIE4 */
    rk_hiword(CRU_SOFTRST_CON(34), 7, 0); /* SRST_A_MMU_PCIE */
    rk_hiword(CRU_SOFTRST_CON(77), 6, 0); /* SRST_REF_PIPE_PHY0 */
    rk_hiword(PHP_SOFTRST_CON(0), 5, 0);  /* SRST_P_PCIE2_PHY0 */

    dprintf(INFO, "kedge2: pcie2x1l2 / combphy0 clocks on\n");
}

status_t kedge2_mcu_init(void) {
    gpio4_a2_vcc5v();
    spin(10000);
    i2c2_hw_init();
    kedge2_wifi_reg_on();
    kedge2_pcie_ungate();
    return NO_ERROR;
}

static void i2c_idle(void) {
    i2c_write(I2C_IEN, 0);
    i2c_write(I2C_IPD, I2C_IPD_ALL);
    i2c_write(I2C_CON, 0);
}

/* u-boot-kedge2 rk_i2c_send_start_bit: START wait ignores NAK. */
static status_t i2c_send_start(uint32_t con) {
    lk_time_t t0 = current_time();

    i2c_write(I2C_IPD, I2C_IPD_ALL);
    i2c_write(I2C_IEN, I2C_STARTIEN);
    i2c_write(I2C_CON, I2C_CON_EN | I2C_CON_START | i2c_cfg | con);
    while (!(i2c_read(I2C_IPD) & I2C_STARTIPD)) {
        if (current_time() - t0 > I2C_TIMEOUT_MS) {
            return ERR_TIMED_OUT;
        }
        spin(1);
    }
    i2c_write(I2C_IPD, I2C_STARTIPD);
    i2c_write(I2C_CON, I2C_CON_EN | i2c_cfg | con);
    return NO_ERROR;
}

static status_t i2c_send_stop(void) {
    status_t err;

    i2c_write(I2C_IPD, I2C_IPD_ALL);
    i2c_write(I2C_CON, I2C_CON_EN | i2c_cfg | I2C_CON_STOP);
    i2c_write(I2C_IEN, I2C_STOPIEN);
    err = i2c_wait_ipd(I2C_STOPIPD);
    i2c_idle();
    return err;
}

status_t kedge2_mcu_reg_write(uint8_t reg, uint8_t val) {
    uint32_t txdata;
    status_t err;

    i2c_idle();
    txdata = (MCU_I2C_ADDR << 1) | ((uint32_t)reg << 8) | ((uint32_t)val << 16);
    i2c_write(I2C_TXDATA0, txdata);

    err = i2c_send_start(I2C_CON_EN | I2C_CON_MOD_TX);
    if (err != NO_ERROR) {
        i2c_idle();
        return err;
    }
    i2c_write(I2C_IEN, I2C_MBTFIEN | I2C_NAKRCVIEN);
    i2c_write(I2C_MTXCNT, 3);
    err = i2c_wait_ipd(I2C_MBTFIPD);
    if (err != NO_ERROR) {
        i2c_idle();
        return err;
    }
    return i2c_send_stop();
}

status_t kedge2_mcu_reg_read(uint8_t reg, uint8_t *val) {
    uint32_t txdata;
    status_t err;

    i2c_idle();
    /* u-boot-kedge2 rockchip_i2c_xfer: write reg, then TRX read r_len=0. */
    txdata = (MCU_I2C_ADDR << 1) | ((uint32_t)reg << 8);
    i2c_write(I2C_TXDATA0, txdata);
    err = i2c_send_start(I2C_CON_EN | I2C_CON_MOD_TX);
    if (err != NO_ERROR) {
        i2c_idle();
        return err;
    }
    i2c_write(I2C_IEN, I2C_MBTFIEN | I2C_NAKRCVIEN);
    i2c_write(I2C_MTXCNT, 2);
    err = i2c_wait_ipd(I2C_MBTFIPD);
    if (err != NO_ERROR) {
        i2c_idle();
        return err;
    }

    i2c_write(I2C_CON, 0);
    i2c_write(I2C_MRXADDR, (1u << 24) | ((MCU_I2C_ADDR << 1) | 1u));
    i2c_write(I2C_MRXRADDR, 0);
    err = i2c_send_start(I2C_CON_EN | I2C_CON_MOD_TRX | I2C_CON_LASTACK);
    if (err != NO_ERROR) {
        i2c_idle();
        return err;
    }
    i2c_write(I2C_IEN, I2C_MBRFIEN | I2C_NAKRCVIEN);
    i2c_write(I2C_MRXCNT, 1);
    err = i2c_wait_ipd(I2C_MBRFIPD);
    if (err != NO_ERROR) {
        i2c_idle();
        return err;
    }
    *val = (uint8_t)i2c_read(I2C_RXDATA0);
    return i2c_send_stop();
}

#if WITH_LIB_CONSOLE

static void mcu_usage(void) {
    printf("usage: mcu fan <on|off> | mcu mw <reg> <val> | mcu mr <reg> | mcu dump\n");
}

static int mcu_dump_range(uint8_t start, uint8_t count) {
    uint8_t i;
    uint8_t val;
    status_t err;

    for (i = 0; i < count; i++) {
        if ((i & 0xfu) == 0) {
            printf("%02x:", start + i);
        }
        err = kedge2_mcu_reg_read(start + i, &val);
        if (err != NO_ERROR) {
            printf(" --");
        } else {
            printf(" %02x", val);
        }
        if ((i & 0xfu) == 0xfu || i + 1u == count) {
            printf("\n");
        }
    }
    return 0;
}

static int cmd_mcu(int argc, const console_cmd_args *argv) {
    status_t err;

    if (argc == 3 && !strcmp(argv[1].str, "fan")) {
        uint8_t speed;

        if (!strcmp(argv[2].str, "on")) {
            speed = MCU_FAN_ON;
        } else if (!strcmp(argv[2].str, "off")) {
            speed = MCU_FAN_OFF;
        } else {
            mcu_usage();
            return ERR_INVALID_ARGS;
        }

        kedge2_mcu_init();
        err = kedge2_mcu_reg_write(MCU_REG_FAN_CTRL, speed);
        if (err != NO_ERROR) {
            printf("mcu: fan write failed (%d)\n", err);
            return err;
        }
        printf("mcu: fan %s\n", speed ? "on" : "off");
        return 0;
    }

    if (argc == 4 && !strcmp(argv[1].str, "mw")) {
        uint8_t reg = (uint8_t)argv[2].u;
        uint8_t val = (uint8_t)argv[3].u;

        kedge2_mcu_init();
        err = kedge2_mcu_reg_write(reg, val);
        if (err != NO_ERROR) {
            printf("mcu: write 0x%02x failed (%d)\n", reg, err);
            return err;
        }
        printf("mcu: 0x%02x <- 0x%02x\n", reg, val);
        return 0;
    }

    if (argc == 3 && !strcmp(argv[1].str, "mr")) {
        uint8_t reg = (uint8_t)argv[2].u;
        uint8_t val;

        kedge2_mcu_init();
        err = kedge2_mcu_reg_read(reg, &val);
        if (err != NO_ERROR) {
            printf("mcu: read 0x%02x failed (%d)\n", reg, err);
            return err;
        }
        printf("mcu: 0x%02x = 0x%02x\n", reg, val);
        return 0;
    }

    if (argc == 2 && !strcmp(argv[1].str, "dump")) {
        kedge2_mcu_init();
        printf("mcu: 0x00-0x2f\n");
        mcu_dump_range(0x00, 0x30);
        printf("mcu: 0x80-0x9f\n");
        mcu_dump_range(0x80, 0x20);
        return 0;
    }

    mcu_usage();
    return ERR_INVALID_ARGS;
}

STATIC_COMMAND_START
STATIC_COMMAND("mcu", "Edge2 MCU fan on|off / mw|mr <reg> [val]", &cmd_mcu)
STATIC_COMMAND_END(mcu);
#endif

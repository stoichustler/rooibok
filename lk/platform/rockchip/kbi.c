/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 *
 * Khadas Bootloader Instructions. Port of u-boot-kedge2 cmd/kbi.c.
 * MCU is i2c2 0x18 (mcu.c). hwver is SARADC channel 5.
 */
#include <platform/rockchip.h>
#include <platform/kedge2-mcu.h>

#include <lk/console_cmd.h>
#include <lk/err.h>
#include <lk/reg.h>
#include <platform/time.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#if WITH_LIB_CONSOLE

#define REG_USID            0x06
#define REG_VERSION         0x12
#define REG_BOOT_EN_DCIN    0x21
#define REG_BOOT_EN_RTC     0x22
#define REG_LED_ON          0x23
#define REG_LED_OFF         0x24
#define REG_LED_RGB_ON_R    0x25
#define REG_LED_RGB_ON_G    0x26
#define REG_LED_RGB_ON_B    0x27
#define REG_LED_RGB_OFF_R   0x28
#define REG_LED_RGB_OFF_G   0x29
#define REG_LED_RGB_OFF_B   0x2A

#define LED_OFF_MODE            0x0
#define LED_ON_MODE             0x1
#define LED_RGB_HEARTBEAT_MODE  0xf

#define LED_SYSTEM_OFF  0
#define LED_SYSTEM_ON   1

#define VERSION_LENGTH  2
#define USID_LENGTH     7

#define HW_VERSION_ADC_VALUE_TOLERANCE  0x28
#define HW_VERSION_ADC_VAL_EDGE2_V11    0x2b3
#define HW_VERSION_ADC_VAL_EDGE2_V12    0x56d
#define HW_VERSION_ADC_VAL_EDGE2_V13    0x807

#define CRU_BASE_PHYS     0xfd7c0000UL
#define SARADC_BASE_PHYS  0xfec10000UL
#define CRU_BASE          (KERNEL_BASE + CRU_BASE_PHYS)
#define SARADC_BASE       (KERNEL_BASE + SARADC_BASE_PHYS)

#define CRU_CLKSEL_CON(n)  (CRU_BASE + 0x300u + (n) * 4u)
#define CRU_CLKGATE_CON(n) (CRU_BASE + 0x800u + (n) * 4u)
#define CRU_SOFTRST_CON(n) (CRU_BASE + 0xa00u + (n) * 4u)

#define SARADC2_CONV_CON    0x00
#define SARADC_T_PD_SOC     0x04
#define SARADC_T_DAS_SOC    0x0c
#define SARADC2_END_INT_EN  0x104
#define SARADC2_END_INT_ST  0x110
#define SARADC2_DATA_BASE   0x120

#define SARADC2_EN_END_INT  (1u << 0)
#define SARADC2_START       (1u << 4)
#define SARADC2_SINGLE_MODE (1u << 5)
#define SARADC_CH_HWVER     5
#define SARADC_TIMEOUT_MS   100u

static const char *const led_mode_str[] = {
    "off",
    "on",
    "r_breathe",
    "g_breathe",
    "b_breathe",
    "rg_breathe",
    "rb_breathe",
    "gb_breathe",
    "rgb_breathe",
    "r_heartbeat",
    "g_heartbeat",
    "b_heartbeat",
    "rg_heartbeat",
    "rb_heartbeat",
    "gb_heartbeat",
    "rgb_heartbeat",
};

static void kbi_usage(void) {
    printf("kbi version - read version information\n"
           "kbi usid - read usid information\n"
           "kbi hwver - read board hardware version\n"
           "kbi led [systemoff|systemon] w [r|g|b|rg|rb|gb|rgb] <off|on|breathe|heartbeat>\n"
           "kbi led [systemoff|systemon] r [r|g|b|rg|rb|gb|rgb]\n"
           "kbi trigger [rtc|dcin] w <0|1>\n"
           "kbi trigger [rtc|dcin] r\n");
}

static int led_str_to_mode(const char *str) {
    unsigned i;

    if (!str) {
        return -1;
    }
    for (i = 0; i < sizeof(led_mode_str) / sizeof(led_mode_str[0]); i++) {
        if (!strcmp(str, led_mode_str[i])) {
            return (int)i;
        }
    }
    return -1;
}

static unsigned led_rgb_mask(const char *led) {
    if (!strcmp(led, "r")) {
        return 1u;
    }
    if (!strcmp(led, "g")) {
        return 2u;
    }
    if (!strcmp(led, "b")) {
        return 4u;
    }
    if (!strcmp(led, "rg")) {
        return 3u;
    }
    if (!strcmp(led, "rb")) {
        return 5u;
    }
    /* [20261215] U-Boot parser accepts gb; set_led_mode only matched bg. */
    if (!strcmp(led, "gb") || !strcmp(led, "bg")) {
        return 6u;
    }
    if (!strcmp(led, "rgb")) {
        return 7u;
    }
    return 0;
}

static status_t kbi_read(uint8_t reg, uint8_t *val) {
    status_t err = kedge2_mcu_reg_read(reg, val);

    if (err != NO_ERROR) {
        printf("kbi: read 0x%02x failed (%d)\n", reg, err);
    }
    return err;
}

static status_t kbi_write(uint8_t reg, uint8_t val) {
    status_t err = kedge2_mcu_reg_write(reg, val);

    if (err != NO_ERROR) {
        printf("kbi: write 0x%02x failed (%d)\n", reg, err);
    }
    return err;
}

static status_t kbi_read_block(uint8_t start, int count, uint8_t *val) {
    int i;
    status_t err;

    for (i = 0; i < count; i++) {
        err = kbi_read((uint8_t)(start + i), &val[i]);
        if (err != NO_ERROR) {
            return err;
        }
    }
    return NO_ERROR;
}

static int do_kbi_version(void) {
    uint8_t version[VERSION_LENGTH];
    int i;
    status_t err;

    err = kbi_read_block(REG_VERSION, VERSION_LENGTH, version);
    if (err != NO_ERROR) {
        return err;
    }
    printf("version: ");
    for (i = 0; i < VERSION_LENGTH; i++) {
        printf("%02x ", version[i]);
    }
    printf("\n");
    return 0;
}

static int do_kbi_usid(void) {
    uint8_t usid[USID_LENGTH];
    status_t err;

    err = kbi_read_block(REG_USID, USID_LENGTH, usid);
    if (err != NO_ERROR) {
        return err;
    }
    printf("usid:%02X%02X%02X%02X%02X%02X%02X\n",
           usid[0], usid[1], usid[2], usid[3], usid[4], usid[5], usid[6]);
    return 0;
}

static int get_led_mode(int type) {
    uint8_t mode;
    uint8_t r, g, b;
    uint8_t mode_reg, r_reg, g_reg, b_reg;
    const char *tag;
    status_t err;

    if (type == LED_SYSTEM_OFF) {
        mode_reg = REG_LED_OFF;
        r_reg = REG_LED_RGB_OFF_R;
        g_reg = REG_LED_RGB_OFF_G;
        b_reg = REG_LED_RGB_OFF_B;
        tag = "systemoff";
    } else {
        mode_reg = REG_LED_ON;
        r_reg = REG_LED_RGB_ON_R;
        g_reg = REG_LED_RGB_ON_G;
        b_reg = REG_LED_RGB_ON_B;
        tag = "systemon";
    }

    err = kbi_read(mode_reg, &mode);
    if (err != NO_ERROR) {
        return err;
    }
    if (mode > LED_RGB_HEARTBEAT_MODE) {
        printf("read led mode err\n");
        return ERR_IO;
    }
    if (mode == LED_ON_MODE || mode == LED_OFF_MODE) {
        err = kbi_read(r_reg, &r);
        if (err != NO_ERROR) {
            return err;
        }
        err = kbi_read(g_reg, &g);
        if (err != NO_ERROR) {
            return err;
        }
        err = kbi_read(b_reg, &b);
        if (err != NO_ERROR) {
            return err;
        }
        printf("[%s] led mode: %s[R:0x%02x G:0x%02x B:0x%02x]\n",
               tag, led_mode_str[mode], r, g, b);
    } else {
        printf("[%s] led mode: %s\n", tag, led_mode_str[mode]);
    }
    return 0;
}

static int set_led_mode(int type, const char *led, int mode) {
    uint8_t mode_reg, r_reg, g_reg, b_reg;
    uint8_t rgb;
    unsigned mask;
    status_t err;

    if (type == LED_SYSTEM_OFF) {
        mode_reg = REG_LED_OFF;
        r_reg = REG_LED_RGB_OFF_R;
        g_reg = REG_LED_RGB_OFF_G;
        b_reg = REG_LED_RGB_OFF_B;
    } else {
        mode_reg = REG_LED_ON;
        r_reg = REG_LED_RGB_ON_R;
        g_reg = REG_LED_RGB_ON_G;
        b_reg = REG_LED_RGB_ON_B;
    }

    if (mode != LED_OFF_MODE && mode != LED_ON_MODE) {
        return kbi_write(mode_reg, (uint8_t)mode);
    }

    mask = led_rgb_mask(led);
    if (!mask) {
        return ERR_INVALID_ARGS;
    }
    rgb = (mode == LED_OFF_MODE) ? 0x00 : 0xff;

    /* [20261215] rgb+off writes LED_OFF_MODE; other on/off write LED_ON_MODE. */
    if (mode == LED_OFF_MODE && mask == 7u) {
        err = kbi_write(mode_reg, LED_OFF_MODE);
    } else {
        err = kbi_write(mode_reg, LED_ON_MODE);
    }
    if (err != NO_ERROR) {
        return err;
    }
    if (mask & 1u) {
        err = kbi_write(r_reg, rgb);
        if (err != NO_ERROR) {
            return err;
        }
    }
    if (mask & 2u) {
        err = kbi_write(g_reg, rgb);
        if (err != NO_ERROR) {
            return err;
        }
    }
    if (mask & 4u) {
        err = kbi_write(b_reg, rgb);
        if (err != NO_ERROR) {
            return err;
        }
    }
    return 0;
}

static int do_kbi_led(int argc, const console_cmd_args *argv) {
    int type;
    int led_mode;
    char led_mode_str_buf[32];

    if (argc < 5) {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }
    if (!strcmp(argv[2].str, "systemoff")) {
        type = LED_SYSTEM_OFF;
    } else if (!strcmp(argv[2].str, "systemon")) {
        type = LED_SYSTEM_ON;
    } else {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }

    if (!strcmp(argv[3].str, "r")) {
        return get_led_mode(type);
    }
    if (strcmp(argv[3].str, "w") != 0) {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }
    if (argc < 6) {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }

    if (!strcmp(argv[5].str, "on") || !strcmp(argv[5].str, "off")) {
        if (!led_rgb_mask(argv[4].str)) {
            kbi_usage();
            return ERR_INVALID_ARGS;
        }
        snprintf(led_mode_str_buf, sizeof(led_mode_str_buf), "%s", argv[5].str);
    } else {
        snprintf(led_mode_str_buf, sizeof(led_mode_str_buf), "%s_%s",
                 argv[4].str, argv[5].str);
    }

    led_mode = led_str_to_mode(led_mode_str_buf);
    if (led_mode < 0) {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }
    return set_led_mode(type, argv[4].str, led_mode);
}

static int do_kbi_trigger(int argc, const console_cmd_args *argv) {
    uint8_t reg;
    uint8_t val;
    const char *name;
    status_t err;

    if (argc < 4) {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }
    if (!strcmp(argv[2].str, "rtc")) {
        reg = REG_BOOT_EN_RTC;
        name = "rtc";
    } else if (!strcmp(argv[2].str, "dcin")) {
        reg = REG_BOOT_EN_DCIN;
        name = "dcin";
    } else {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }

    if (!strcmp(argv[3].str, "r")) {
        err = kbi_read(reg, &val);
        if (err != NO_ERROR) {
            return err;
        }
        printf("boot %s: %s\n", name, val == 1 ? "enable" : "disable");
        return 0;
    }
    if (strcmp(argv[3].str, "w") != 0 || argc < 5) {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }
    if (strcmp(argv[4].str, "0") != 0 && strcmp(argv[4].str, "1") != 0) {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }
    return kbi_write(reg, (uint8_t)argv[4].u);
}

static const char *hw_version_str(unsigned hw_ver) {
    switch (hw_ver) {
        case HW_VERSION_ADC_VAL_EDGE2_V11:
            return "EDGE2.V11";
        case HW_VERSION_ADC_VAL_EDGE2_V12:
            return "EDGE2.V12";
        case HW_VERSION_ADC_VAL_EDGE2_V13:
            return "EDGE2.V13";
        default:
            return "Unknow";
    }
}

static status_t saradc_read_hwver(unsigned *out) {
    uint32_t conv;
    uint32_t st;
    lk_time_t t0;

    /* [20261215] CLK_SARADC = 24 MHz / 24 = 1 MHz. u-boot-kedge2 clk_rk3588. */
    mmio_write32((volatile uint32_t *)CRU_CLKSEL_CON(40),
                 (((1u << 14) | (0xffu << 6)) << 16) | (1u << 14) | (23u << 6));
    /* Ungate PCLK_SARADC (bit 14) and CLK_SARADC (bit 15). */
    mmio_write32((volatile uint32_t *)CRU_CLKGATE_CON(11),
                 (1u << (14 + 16)) | (1u << (15 + 16)));
    /* Pulse SRST_P_SARADC (SOFTRST_CON11 bit 14). */
    mmio_write32((volatile uint32_t *)CRU_SOFTRST_CON(11),
                 (1u << (14 + 16)) | (1u << 14));
    spin(10);
    mmio_write32((volatile uint32_t *)CRU_SOFTRST_CON(11), 1u << (14 + 16));

    mmio_write32((volatile uint32_t *)(SARADC_BASE + SARADC_T_PD_SOC), 0x20);
    mmio_write32((volatile uint32_t *)(SARADC_BASE + SARADC_T_DAS_SOC), 0x0c);
    mmio_write32((volatile uint32_t *)(SARADC_BASE + SARADC2_END_INT_EN),
                 (SARADC2_EN_END_INT << 16) | SARADC2_EN_END_INT);
    conv = SARADC2_START | SARADC2_SINGLE_MODE | SARADC_CH_HWVER;
    mmio_write32((volatile uint32_t *)(SARADC_BASE + SARADC2_CONV_CON),
                 (conv << 16) | conv);
    spin(100);

    t0 = current_time();
    while (1) {
        st = mmio_read32((volatile uint32_t *)(SARADC_BASE + SARADC2_END_INT_ST));
        if (st & SARADC2_EN_END_INT) {
            break;
        }
        if (current_time() - t0 > SARADC_TIMEOUT_MS) {
            printf("kbi: saradc timeout\n");
            return ERR_TIMED_OUT;
        }
        spin(1);
    }
    mmio_write32((volatile uint32_t *)(SARADC_BASE + SARADC2_END_INT_ST), 1);
    *out = mmio_read32((volatile uint32_t *)(SARADC_BASE + SARADC2_DATA_BASE +
                                             SARADC_CH_HWVER * 4u)) & 0xfffu;
    return NO_ERROR;
}

static int do_kbi_hwver(void) {
    unsigned val;
    unsigned hw_ver;
    status_t err;

    err = saradc_read_hwver(&val);
    if (err != NO_ERROR) {
        return err;
    }
    printf("SARADC channel(%d) is %u.\n", SARADC_CH_HWVER, val);

    if (val >= HW_VERSION_ADC_VAL_EDGE2_V11 - HW_VERSION_ADC_VALUE_TOLERANCE &&
        val <= HW_VERSION_ADC_VAL_EDGE2_V11 + HW_VERSION_ADC_VALUE_TOLERANCE) {
        hw_ver = HW_VERSION_ADC_VAL_EDGE2_V11;
    } else if (val >= HW_VERSION_ADC_VAL_EDGE2_V12 - HW_VERSION_ADC_VALUE_TOLERANCE &&
               val <= HW_VERSION_ADC_VAL_EDGE2_V12 + HW_VERSION_ADC_VALUE_TOLERANCE) {
        hw_ver = HW_VERSION_ADC_VAL_EDGE2_V12;
    } else if (val >= HW_VERSION_ADC_VAL_EDGE2_V13 - HW_VERSION_ADC_VALUE_TOLERANCE &&
               val <= HW_VERSION_ADC_VAL_EDGE2_V13 + HW_VERSION_ADC_VALUE_TOLERANCE) {
        hw_ver = HW_VERSION_ADC_VAL_EDGE2_V13;
    } else {
        hw_ver = 0;
    }

    printf("saradc: 0x%x, hw_ver: 0x%x (%s)\n", val, hw_ver, hw_version_str(hw_ver));
    return 0;
}

static int cmd_kbi(int argc, const console_cmd_args *argv) {
    status_t err;

    if (argc < 2) {
        kbi_usage();
        return ERR_INVALID_ARGS;
    }

    if (!strcmp(argv[1].str, "hwver")) {
        return do_kbi_hwver();
    }
    if (!strcmp(argv[1].str, "init")) {
        return kedge2_mcu_init();
    }

    err = kedge2_mcu_init();
    if (err != NO_ERROR) {
        return err;
    }

    if (!strcmp(argv[1].str, "version")) {
        return do_kbi_version();
    }
    if (!strcmp(argv[1].str, "usid")) {
        return do_kbi_usid();
    }
    if (!strcmp(argv[1].str, "led")) {
        return do_kbi_led(argc, argv);
    }
    if (!strcmp(argv[1].str, "trigger")) {
        return do_kbi_trigger(argc, argv);
    }

    kbi_usage();
    return ERR_INVALID_ARGS;
}

STATIC_COMMAND_START
STATIC_COMMAND("kbi", "Khadas Bootloader Instructions", &cmd_kbi)
STATIC_COMMAND_END(kbi);

#endif

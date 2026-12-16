# LK as BL33 on Khadas Edge 2 (RK3588S). TFA PLAT=rk3588.
# Linked at 0x00a00000 (same FIT slot as rk3566). Kernel + ramdisk from eMMC GPT.
LK_BOOTLOADER := 1
LK_FIRMWARE := rk
WITH_SMP := 0
KERNEL_LOAD_OFFSET := 0x00a00000
MEMSIZE := 0x40000000

MODULES += \
    app/lkboot \
    app/shell \
    lib/version \

include project/target/rk3588.mk

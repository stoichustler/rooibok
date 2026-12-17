# LK as BL33 on Khadas Edge 2 (RK3588S). TFA PLAT=rk3588.
# Linked at 0x00a00000 (same FIT slot as rk3566). Host FIT from GPT `rooibok`.
# Rooibok host RAM is 256 MiB (ends 0x10000000). Do not map UOS/AIBox.
LK_BOOTLOADER := 1
LK_FIRMWARE := rk
WITH_SMP := 0
KERNEL_LOAD_OFFSET := 0x00a00000
MEMSIZE := 0x10000000

GLOBAL_DEFINES += \
    MEMORY_BASE_PHYS=0x00200000UL \
    MEMORY_APERTURE_SIZE=0x0fe00000UL \
    LKBOOT_KERNEL_PHYS=0x04000000UL \
    LKBOOT_KERNEL_MAX=0x04000000UL \
    LKBOOT_RAMDISK_PHYS=0x04800000UL \
    LKBOOT_RAMDISK_MAX=0x0b800000UL

MODULES += \
    app/lkboot \
    app/shell \
    lib/version \

include project/target/rk3588.mk

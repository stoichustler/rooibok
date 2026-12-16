# [20261214] aibox-vboot on RK3566. Same role as rk3588-vboot: not lkboot.
LK_BOOTLOADER := 1
LK_FIRMWARE := rk
WITH_SMP := 0
KERNEL_LOAD_OFFSET := 0x00a00000
MEMSIZE := 0x40000000

MODULES += \
    app/vboot \
    app/shell \
    lib/version \

include project/target/rk3566.mk

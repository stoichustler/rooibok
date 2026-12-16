# [20261214] aibox-vboot: FIT BL for SOS/aibox on Momentum, not lkboot.
# Serial/GIC come from the hypervisor guest DTB; this is GPT FIT -> Linux.
LK_BOOTLOADER := 1
LK_FIRMWARE := rk
WITH_SMP := 0
KERNEL_LOAD_OFFSET := 0x00a00000
MEMSIZE := 0x40000000

MODULES += \
    app/vboot \
    app/shell \
    lib/version \

include project/target/rk3588.mk

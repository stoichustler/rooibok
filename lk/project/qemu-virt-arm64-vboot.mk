# [20261214] aibox-vboot on QEMU. FIT load is RK GPT; command fails on fw_cfg.
LK_BOOTLOADER := 1
LK_FIRMWARE := qemu
WITH_SMP := 0
KERNEL_LOAD_OFFSET := 0x20000000
MEMSIZE := 0x40000000

MODULES += \
    app/vboot \
    app/shell \
    lib/version \

include project/target/qemu-virt-arm64.mk

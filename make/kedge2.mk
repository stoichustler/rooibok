# BOARD=kedge2 — Khadas Edge 2 (RK3588S).
# Host RAM is 256 MiB (0x00000000..0x10000000). Kernel at 64 MiB, ZBI
# under that window. Do not use the old 0x0a200000 ramdisk address.

BOARD_GNI := //boards/kedge2.gni
BOARD_IS_EMU := 0

FIT_KERNEL_LOAD := 0x04000000
FIT_RAMDISK_LOAD := 0x04800000

LK_PROJECT := rk3588-lkboot
LK_VBOOT_UOS_PROJECT := rk3588-vboot-uos
LK_VBOOT_AIBOX_PROJECT := rk3588-vboot-aibox
TFA_PLAT := rk3588
LK_ITS := $(ROOT)/lk/its/rk3588.its
LK_BL31 := elf
LK_FLASH := 1

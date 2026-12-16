# BOARD=kedge2 — Khadas Edge 2 (RK3588S).

BOARD_GNI := //boards/arm64.gni
BOARD_IS_EMU := 0

FIT_KERNEL_LOAD := 0x04000000
FIT_RAMDISK_LOAD := 0x0a200000

LK_PROJECT := rk3588-lkboot
TFA_PLAT := rk3588
LK_ITS := $(ROOT)/lk/its/rk3588.its
LK_BL31 := elf
LK_FLASH := 1

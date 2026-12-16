# BOARD=qemu — QEMU virt arm64.

BOARD_GNI := //boards/rooibok-qemu-arm64.gni
BOARD_IS_EMU := 1

FIT_KERNEL_LOAD := 0x40200000
FIT_RAMDISK_LOAD := 0x44000000

LK_PROJECT := qemu-virt-arm64-lkboot
LK_TEE_PROJECT := qemu-virt-arm64-trusty
TFA_PLAT := qemu
TFA_FLAGS := RESET_TO_BL31=1 SPD=trusty QEMU_USE_GIC_DRIVER=QEMU_GICV3
LK_ITS := $(ROOT)/lk/its/qemu.its
LK_BL31 := bin

QEMU_RUN := 1
QEMU_MACHINE := virt-9.2,highmem-ecam=off,gic-version=3,virtualization=true
QEMU_CPU := max
QEMU_MEM := 4096
QEMU_SMP := 4

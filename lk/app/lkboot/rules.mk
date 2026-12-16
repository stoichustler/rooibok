LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

MODULE_DEPS += \
	lib/console \
	lib/fdt

LK_FIRMWARE ?= qemu

ifneq ($(LKBOOT_KERNEL_PART),)
GLOBAL_DEFINES += LKBOOT_KERNEL_PART=\"$(LKBOOT_KERNEL_PART)\"
endif
ifneq ($(LKBOOT_RAMDISK_PART),)
GLOBAL_DEFINES += LKBOOT_RAMDISK_PART=\"$(LKBOOT_RAMDISK_PART)\"
endif

MODULE_SRCS += \
	$(LOCAL_DIR)/firmware-$(LK_FIRMWARE).c \
	$(LOCAL_DIR)/lkboot.c

include make/module.mk

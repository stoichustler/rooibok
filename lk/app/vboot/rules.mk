LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

MODULE_DEPS += \
	lib/console \
	lib/fdt

LK_FIRMWARE ?= qemu

# [20261215] Guest vboot log prefix is [VEE], not host [HEE].
GLOBAL_DEFINES += LK_VBOOT=1

ifneq ($(VBOOT_FIT_PART),)
GLOBAL_DEFINES += VBOOT_FIT_PART=\"$(VBOOT_FIT_PART)\"
endif
ifneq ($(VBOOT_FIT_PHYS),)
GLOBAL_DEFINES += VBOOT_FIT_PHYS=$(VBOOT_FIT_PHYS)
endif
ifneq ($(VBOOT_AUTORUN),)
GLOBAL_DEFINES += VBOOT_AUTORUN=1
endif

ifeq ($(VBOOT_FIT_PHYS),)
MODULE_SRCS += $(LOCAL_DIR)/firmware-$(LK_FIRMWARE).c
else
MODULE_SRCS += $(LOCAL_DIR)/firmware-ram.c
endif

MODULE_SRCS += \
	$(LOCAL_DIR)/vboot.c

include make/module.mk

LOCAL_DIR := $(GET_LOCAL_DIR)

MODULE := $(LOCAL_DIR)

ARCH := arm64
ARM_CPU ?= cortex-a55
WITH_SMP ?= 0
LK_HEAP_IMPLEMENTATION ?= dlmalloc

MEMBASE := 0x00000000
MEMSIZE ?= 0x40000000
KERNEL_LOAD_OFFSET ?= 0x00a00000

RK_SOC ?= rk356x
RK_BOARD_DTS ?= $(LOCAL_DIR)/../../boards/zero3w/rk3566-zero3w.dts

ifeq ($(RK_SOC),rk3588)
GLOBAL_DEFINES += RK_SOC_RK3588=1
else
GLOBAL_DEFINES += RK_SOC_RK356X=1
endif

ifeq ($(RK_BOARD),kedge2)
GLOBAL_DEFINES += RK_BOARD_KEDGE2=1
endif

RK_DTB := $(call TOBUILDDIR,$(LOCAL_DIR)/rk.dtb)
RK_GEN_DTB := $(LOCAL_DIR)/../../boards/gen_dtb.sh

$(RK_DTB): $(RK_BOARD_DTS)
	@$(MKDIR)
	$(NOECHO)$(RK_GEN_DTB) $< $@

MODULE_SRCDEPS += $(RK_DTB)
MODULE_COMPILEFLAGS += -DRK_DTB_BIN=\"$(RK_DTB)\"

MODULE_SRCS += \
    $(LOCAL_DIR)/debug.c \
    $(LOCAL_DIR)/mmc.c \
    $(LOCAL_DIR)/platform.c \
    $(LOCAL_DIR)/dtb.S

ifeq ($(RK_BOARD),kedge2)
MODULE_SRCS += \
    $(LOCAL_DIR)/mcu.c \
    $(LOCAL_DIR)/kbi.c
endif

MODULE_DEPS += \
    dev/interrupt/arm_gic \
    dev/power/psci \
    dev/timer/arm_generic \
    dev/uart/dwc8250 \
    lib/cbuf \
    lib/console \
    lib/fdtwalk

GLOBAL_DEFINES += \
    MEMBASE=$(MEMBASE) \
    MEMSIZE=$(MEMSIZE) \
    PLATFORM_SUPPORTS_PANIC_SHELL=1 \
    CONSOLE_HAS_INPUT_BUFFER=1 \
    TIMER_ARM_GENERIC_SELECTED=CNTV \
    MMU_WITH_TRAMPOLINE=1

ifeq ($(call TOBOOL,$(LK_BOOTLOADER)),true)
GLOBAL_DEFINES += LK_BOOTLOADER=1
endif

LINKER_SCRIPT += \
    $(BUILDDIR)/system-onesegment.ld

include make/module.mk

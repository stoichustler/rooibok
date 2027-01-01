# Rooibok OS + LK (bootloader).
#
#   export ROOIBOK_SDK=/path/to/rooibok-sdk
#   make BOARD=qemu        # Rooibok product + LK
#   make BOARD=qemu ROOIBOK_SDK=../rooibok-sdk
#   make qemu              # boot the assembled product in QEMU
#   make lk BOARD=qemu     # LK only
#   make BOARD=kedge2
#   make flash BOARD=kedge2  # write existing images; does not build
#   SDK= is an alias for ROOIBOK_SDK.
#
# Board knobs live in make/<board>.mk. Adding a board is a new file there.
# Does not put SDK files or symlinks in the source tree. GN sees
# $ROOIBOK_SDK via a generated view under out/<board>/srcroot/.
# srcroot links are relative so out/ stays incremental after the tree
# is remounted at a new absolute path (SSD on another PC).

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BOARD ?= qemu
PRODUCT ?= rooibok
JOBS ?= $(shell nproc 2>/dev/null || echo 8)
BOARDS := $(sort $(basename $(notdir $(wildcard $(ROOT)/make/*.mk))))
BOARD_MK := $(ROOT)/make/$(BOARD).mk

ifeq ($(origin ROOIBOK_SDK),undefined)
  ifdef SDK
    ROOIBOK_SDK := $(abspath $(SDK))
  else ifneq ($(wildcard $(ROOT)/../rooibok-sdk/prebuilt/third_party/gn),)
    ROOIBOK_SDK := $(abspath $(ROOT)/../rooibok-sdk)
  endif
endif

ifeq ($(ROOIBOK_SDK),)
  $(error set ROOIBOK_SDK to the SDK tree (prebuilt/ + third_party/))
endif
# Command-line ROOIBOK_SDK=../rooibok-sdk is relative to cwd; LK make -C
# lk would then look under lk/../rooibok-sdk. Always resolve now.
ROOIBOK_SDK := $(abspath $(ROOIBOK_SDK))
# Relative to ROOT so out/ survives the tree moving (SSD remount, new host).
SDK_REL := $(shell realpath --relative-to=$(ROOT) $(ROOIBOK_SDK))

ifeq ($(wildcard $(BOARD_MK)),)
  $(error unknown BOARD '$(BOARD)'; add make/$(BOARD).mk (have: $(BOARDS)))
endif
include $(BOARD_MK)

BOARD_IS_EMU ?= 0
LK_FLASH ?= 0
QEMU_RUN ?= 0
LK_BL31 ?= elf
TFA_FLAGS ?=
LK_TEE_PROJECT ?=

# Fuchsia GN host tag is linux-x64; this SDK uses linux-amd64.
HOST_TAG_SDK := linux-amd64
HOST_TAG_GN  := linux-x64

OUT      := $(ROOT)/out/$(BOARD)
SRCROOT  := $(OUT)/srcroot
ARGS_GN  := $(OUT)/args.gn
NINJA    := $(OUT)/build.ninja
# Incremental rustc cache. Empty unless the caller sets RUST_INCREMENTAL=1
# (or a path). Off by default: rustc incremental can grow huge and go stale.
ifeq ($(RUST_INCREMENTAL),1)
  RUST_INCREMENTAL := .rust-incremental
endif

NINJA_BIN := $(ROOIBOK_SDK)/prebuilt/third_party/ninja/$(HOST_TAG_SDK)/ninja
CLANG_BIN := $(ROOIBOK_SDK)/prebuilt/third_party/clang/$(HOST_TAG_SDK)/bin
PY_BIN    := $(ROOIBOK_SDK)/prebuilt/third_party/python3/$(HOST_TAG_SDK)/bin
PY_GN     := $(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/python3.11
RUST_HOST := $(ROOIBOK_SDK)/prebuilt/third_party/rust/host/$(HOST_TAG_SDK)

PRODUCT_GNI := //rooibok/$(PRODUCT).gni

QEMU_BIN := $(ROOIBOK_SDK)/prebuilt/third_party/qemu/$(HOST_TAG_SDK)/bin/qemu-system-aarch64
SYSTEM_A := $(OUT)/obj/build/images/fuchsia/product_bundle/system_a
BOOT_SHIM := $(SYSTEM_A)/linux-arm64-boot-shim.bin
FUCHSIA_ZBI := $(SYSTEM_A)/fuchsia.zbi
FXFS_BLK := $(SYSTEM_A)/fxfs.blk
ITS_SRC := $(ROOT)/rooibok/rooibok.its
ROOIBOK_IMG := $(OUT)/rooibok.img

LK_DIR := $(ROOT)/lk
LK_OUT := $(OUT)/lk
LK_GCC := $(ROOIBOK_SDK)/prebuilt/third_party/gcc/$(HOST_TAG_SDK)/bin/aarch64-elf-
LK_BIN := $(LK_OUT)/lk.bin
LK_IMG := $(LK_OUT)/lk.img
TFA_BUILD := $(LK_OUT)/tfa/$(TFA_PLAT)/release

.PHONY: all gen ninja img lk flash qemu clean help ensure-prebuilts \
	srcroot-links prebuilt-links third-party-links
all: img lk

help:
	@echo "make BOARD=<board> [PRODUCT=rooibok] [JOBS=N]  # Rooibok + LK"
	@echo "  boards: $(BOARDS)"
	@echo "make img    # pack boot-shim + fuchsia.zbi into out/$(BOARD)/rooibok.img"
	@echo "make lk     # TFA + host LK FIT"
	@echo "make flash  # write existing images (does not build)"
	@echo "make qemu   # boot the assembled product in QEMU"
	@echo "  RUST_INCREMENTAL=1  # rustc incremental cache under out/<board>/"
	@echo "  ROOIBOK_SDK=$(ROOIBOK_SDK)"
	@echo "  out: $(OUT)"
	@echo "  board: $(BOARD_MK)"

# GN pins python3.11. The SDK ships 3.14, aliased under srcroot. If the
# tree or SDK moved, absolute links dangle. Repair links in place; do not
# make build.ninja depend on the stamps, and do not re-run gn gen (that
# would rewrite absolute flags and rebuild everything).
ensure-prebuilts:
	@if [ ! -f "$(OUT)/.srcroot.stamp" ]; then \
	  $(MAKE) --no-print-directory $(OUT)/.srcroot.stamp $(OUT)/.prebuilt.stamp $(OUT)/.third_party.stamp; \
	else \
	  need_src=0; need_sdk=0; gn_stale=0; \
	  if [ ! -e "$(SRCROOT)/zircon" ] || [ ! -e "$(SRCROOT)/rooibok" ]; then need_src=1; fi; \
	  if [ ! -e "$(SRCROOT)/build/config/BUILDCONFIG.gn" ]; then need_src=1; fi; \
	  if [ ! -e "$(SRCROOT)/bundles/assembly/platform_aibs.gni" ]; then need_src=1; fi; \
	  if [ ! -e "$(SRCROOT)/tools/devshell/lib/vars.sh" ]; then need_src=1; fi; \
	  if ! cmp -s "$(ROOT)/.gn" "$(SRCROOT)/.gn" 2>/dev/null; then gn_stale=1; need_src=1; fi; \
	  case "$$(readlink "$(SRCROOT)/zircon" 2>/dev/null)" in /*) need_src=1;; esac; \
	  if [ ! -e "$(PY_GN)" ]; then need_sdk=1; fi; \
	  if [ "$$(cat $(OUT)/.prebuilt.stamp 2>/dev/null)" != "$(SDK_REL)" ]; then need_sdk=1; fi; \
	  case "$$(readlink "$(PY_GN)" 2>/dev/null)" in /*) need_sdk=1;; esac; \
	  if [ "$$gn_stale" = 1 ]; then \
	    rm -f "$(OUT)/.srcroot.stamp"; \
	    $(MAKE) --no-print-directory $(OUT)/.srcroot.stamp; \
	  elif [ "$$need_src" = 1 ]; then \
	    $(MAKE) --no-print-directory srcroot-links; \
	    touch "$(OUT)/.srcroot.stamp"; \
	  fi; \
	  if [ "$$need_sdk" = 1 ]; then \
	    $(MAKE) --no-print-directory prebuilt-links third-party-links; \
	  fi; \
	fi
	@# Old out/ trees recorded an absolute gn argv0 in the regen rule.
	@if [ -f "$(OUT)/build.ninja" ] && \
	   ! grep -q 'command = srcroot/prebuilt/third_party/gn/' "$(OUT)/build.ninja"; then \
	  gn_cmd="srcroot/prebuilt/third_party/gn/$(HOST_TAG_GN)/gn --root=./srcroot -q --regeneration gen ."; \
	  awk -v cmd="$$gn_cmd" ' \
	    $$0 == "rule gn" { p = 1; print; next } \
	    p && $$0 ~ /^  command = / { print "  command = " cmd; p = 0; next } \
	    { print } \
	  ' "$(OUT)/build.ninja" > "$(OUT)/build.ninja.tmp"; \
	  mv "$(OUT)/build.ninja.tmp" "$(OUT)/build.ninja"; \
	fi

gen: $(NINJA)
	@$(MAKE) --no-print-directory ensure-prebuilts

ninja: $(NINJA)
	@$(MAKE) --no-print-directory ensure-prebuilts
	@cd "$(OUT)" && "$(NINJA_BIN)" -j$(JOBS)

$(NINJA): $(ARGS_GN) $(OUT)/.srcroot.stamp
	@$(MAKE) --no-print-directory ensure-prebuilts
	@# Skip gn gen when args.gn and srcroot did not change. Re-gen rewrites
	@# absolute flags and dirties the tree.
	@if [ ! -f "$@" ] || [ "$(ARGS_GN)" -nt "$@" ] || \
	    [ "$(OUT)/.srcroot.stamp" -nt "$@" ]; then \
	  cd "$(OUT)" && srcroot/prebuilt/third_party/gn/$(HOST_TAG_GN)/gn gen . --root=srcroot || exit 1; \
	  if [ -f "$(OUT)/build.ninja.d" ] && [ "$$(tail -c1 "$(OUT)/build.ninja.d")" != "" ]; then \
	    echo >> "$(OUT)/build.ninja.d"; \
	  fi; \
	fi

$(ARGS_GN): Makefile $(BOARD_MK) | $(OUT)
	@tmp=$@.tmp; \
	{ printf '%s\n' \
	    'import("$(PRODUCT_GNI)")' \
	    'import("$(BOARD_GNI)")' \
	    'rbe_mode = "off"' \
	    'sdk_id = "29.99991231.0.1"' \
	    'kernel_version_string = "rooibok"' \
	    'update_goldens = true' \
	    'clang_prefix = "//prebuilt/third_party/clang/$(HOST_TAG_GN)/bin"' \
	    'rustc_prefix = "//prebuilt/third_party/rust/$(HOST_TAG_GN)"' \
	    'build_info_product = "rooibok"' \
	    'debuginfo = "backtrace"' \
	    'rust_parallel_frontend_threads = 8' \
	    $(if $(RUST_INCREMENTAL),'rust_incremental = "$(RUST_INCREMENTAL)"',); \
	  $(if $(filter 1,$(BOARD_IS_EMU)),, \
	    printf '%s\n' \
	      'board_name = "$(BOARD)"' \
	      'board_is_emu = false' \
	      'build_uefi_disk = false' \
	      'use_gigaboot = false' \
	      'use_vbmeta = false';) \
	} > $$tmp; \
	if [ -f $@ ] && cmp -s $$tmp $@; then rm -f $$tmp; else mv $$tmp $@; fi

$(OUT):
	@mkdir -p $@

# Generated GN root: Rooibok sources by symlink, SDK via overlay.
# Links live only under out/, not in the checkout. Relative so the same
# out/ keeps working after the tree is remounted at a new absolute path.
# srcroot-links / prebuilt-links / third-party-links rewrite only the
# links, so a remount does not rewrite BUILD.gn or jiri timestamps.
srcroot-links: | $(OUT)
	@mkdir -p $(SRCROOT)
	@for n in \
	    .clang-format .clang-tidy .editorconfig \
	    analysis_options.yaml pyproject.toml pyrightconfig.json \
	    rustfmt.toml LICENSE README.md \
	    rooibok \
	    scripts sdk src zircon; do \
	  [ -e "$(ROOT)/$$n" ] || continue; \
	  rm -rf "$(SRCROOT)/$$n"; \
	  ln -sfnr "$(ROOT)/$$n" "$(SRCROOT)/$$n"; \
	done
	@# Overlay moved these under rooibok/; drop leftover srcroot links.
	@rm -rf "$(SRCROOT)/boards" "$(SRCROOT)/products"
	@# GN labels stay //build, //bundles, //tools. Checkout trees live
	@# under rooibok/; alias them in srcroot only.
	@rm -rf "$(SRCROOT)/build" "$(SRCROOT)/bundles" "$(SRCROOT)/tools"
	@ln -sfnr "$(SRCROOT)/rooibok/build" "$(SRCROOT)/build"
	@ln -sfnr "$(SRCROOT)/rooibok/bundles" "$(SRCROOT)/bundles"
	@ln -sfnr "$(SRCROOT)/rooibok/tools" "$(SRCROOT)/tools"

$(OUT)/.srcroot.stamp: Makefile .gn | $(OUT)
	@$(MAKE) --no-print-directory srcroot-links
	@# Regular files in out/ only. Unlink first so we never write through
	@# a symlink into the Rooibok tree.
	@rm -rf "$(SRCROOT)/.gn" "$(SRCROOT)/BUILD.gn" "$(SRCROOT)/integration"
	@cp -a "$(ROOT)/.gn" "$(SRCROOT)/.gn"
	@printf '%s\n' \
	  'group("default") {' \
	  '  testonly = true' \
	  '  deps = [' \
	  '    "//build/images:main_assembly",' \
	  '    "//zircon/kernel:kernel",' \
	  '    "//zircon/kernel/arch/arm64/phys/boot-shim:linux-arm64-boot-shim",' \
	  '  ]' \
	  '}' \
	  'pool("console") {' \
	  '  depth = 1' \
	  '}' \
	  > "$(SRCROOT)/BUILD.gn"
	@# //integration/MILESTONE and //.jiri_root/update_history/latest are
	@# GN/assembly inputs. Keep them in srcroot only.
	@mkdir -p "$(SRCROOT)/docs/gen" "$(SRCROOT)/.jiri_root/update_history" \
	  "$(SRCROOT)/integration"
	@printf '%s\n' '29' > "$(SRCROOT)/integration/MILESTONE"
	@mkdir -p "$(SRCROOT)/rooibok/build/info/jiri_generated"
	@printf '%s\n' '0000000000000000000000000000000000000000' \
	  > "$(SRCROOT)/rooibok/build/info/jiri_generated/integration_daily_commit_hash.txt"
	@date -u +%s \
	  > "$(SRCROOT)/rooibok/build/info/jiri_generated/integration_daily_commit_stamp.txt"
	@date -u +%s \
	  > "$(SRCROOT)/rooibok/build/info/jiri_generated/integration_commit_stamp.txt"
	@printf '%s\n' '0000000000000000000000000000000000000000' \
	  > "$(SRCROOT)/rooibok/build/info/jiri_generated/integration_commit_hash.txt"
	@printf '%s\n' '<snapshot/>' > "$(SRCROOT)/.jiri_root/update_history/latest"
	@# Kernel golden check; update_goldens=true rewrites this on first ninja.
	@if [ ! -f "$(SRCROOT)/docs/gen/boot-options.md" ]; then \
	  printf '%s\n' '# Boot options' > "$(SRCROOT)/docs/gen/boot-options.md"; \
	fi
	@touch $@

prebuilt-links: | $(OUT)
	@mkdir -p $(SRCROOT)/prebuilt/third_party $(SRCROOT)/prebuilt/tools
	@# Host-tag alias linux-amd64 -> linux-x64 for each SDK prebuilt.
	@for p in clang gn ninja go qemu jq rust_bindgen gcc llvm; do \
	  src="$(ROOIBOK_SDK)/prebuilt/third_party/$$p/$(HOST_TAG_SDK)"; \
	  dst="$(SRCROOT)/prebuilt/third_party/$$p"; \
	  if [ -e "$$src" ]; then \
	    mkdir -p "$$dst"; \
	    rm -f "$$dst/$(HOST_TAG_GN)"; \
	    ln -sfnr "$$src" "$$dst/$(HOST_TAG_GN)"; \
	  fi; \
	done
	@# gcc also ships linux-x64 in the SDK; prefer that if present.
	@if [ -d "$(ROOIBOK_SDK)/prebuilt/third_party/gcc/$(HOST_TAG_GN)" ]; then \
	  rm -f "$(SRCROOT)/prebuilt/third_party/gcc/$(HOST_TAG_GN)"; \
	  ln -sfnr "$(ROOIBOK_SDK)/prebuilt/third_party/gcc/$(HOST_TAG_GN)" \
	    "$(SRCROOT)/prebuilt/third_party/gcc/$(HOST_TAG_GN)"; \
	fi
	@# Rust is split host/ + target/ in the SDK. rustc resolves sysroot from
	@# its real path, so wrap it and point rustlib at the target sysroots
	@# that actually contain libcore/libstd. Skip the wipe if the wrapper
	@# is already in place so a stamp rebuild does not invalidate rustc.
	@rust_prefix="$(SRCROOT)/prebuilt/third_party/rust/$(HOST_TAG_GN)"; \
	 rust_fuch="$(ROOIBOK_SDK)/prebuilt/third_party/rust/target/fuchsia"; \
	 if [ ! -x "$$rust_prefix/bin/rustc" ]; then rm -rf "$$rust_prefix"; fi; \
	 mkdir -p "$$rust_prefix/bin" "$$rust_prefix/lib/rustlib"; \
	 ln -sfnr "$(RUST_HOST)/.versions" "$$rust_prefix/.versions"; \
	 ln -sfnr "$$rust_fuch/lib/runtime.json" "$$rust_prefix/lib/runtime.json"; \
	 if [ -d "$$rust_fuch/lib/dist" ]; then \
	   ln -sfnr "$$rust_fuch/lib/dist" "$$rust_prefix/lib/dist"; \
	 fi; \
	 for so in "$(RUST_HOST)/lib/"*.so; do \
	   [ -e "$$so" ] || continue; \
	   ln -sfnr "$$so" "$$rust_prefix/lib/$$(basename "$$so")"; \
	 done; \
	 if [ -d "$(RUST_HOST)/lib/rustlib/src" ]; then \
	   ln -sfnr "$(RUST_HOST)/lib/rustlib/src" "$$rust_prefix/lib/rustlib/src"; \
	 fi; \
	 for t in "$$rust_fuch/lib/rustlib/"*; do \
	   [ -e "$$t" ] || continue; \
	   ln -sfnr "$$t" "$$rust_prefix/lib/rustlib/$$(basename "$$t")"; \
	 done; \
	 for t in x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu; do \
	   src="$(ROOIBOK_SDK)/prebuilt/third_party/rust/target/$$t/lib/rustlib/$$t"; \
	   if [ -d "$$src" ]; then \
	     ln -sfnr "$$src" "$$rust_prefix/lib/rustlib/$$t"; \
	   fi; \
	 done; \
	 rustc_rel=$$(realpath --relative-to="$$rust_prefix/bin" "$(RUST_HOST)/bin"); \
	 for tool in rustc rustdoc; do \
	   { echo '#!/bin/sh'; \
	     echo 'SYSROOT=$$(CDPATH= cd -- "$$(dirname "$$0")/.." && pwd)'; \
	     echo 'exec "$$(dirname "$$0")/'"$$rustc_rel"'/'"$$tool"'" --sysroot "$$SYSROOT" "$$@"'; \
	   } > "$$rust_prefix/bin/$$tool.tmp"; \
	   chmod +x "$$rust_prefix/bin/$$tool.tmp"; \
	   if [ -f "$$rust_prefix/bin/$$tool" ] && cmp -s "$$rust_prefix/bin/$$tool.tmp" "$$rust_prefix/bin/$$tool"; then \
	     rm -f "$$rust_prefix/bin/$$tool.tmp"; \
	   else \
	     mv "$$rust_prefix/bin/$$tool.tmp" "$$rust_prefix/bin/$$tool"; \
	   fi; \
	 done; \
	 for tool in "$(RUST_HOST)/bin/"*; do \
	   base=$$(basename "$$tool"); \
	   [ -e "$$rust_prefix/bin/$$base" ] && continue; \
	   ln -sfnr "$$tool" "$$rust_prefix/bin/$$base"; \
	 done
	@# Python: SDK is 3.14, GN looks for python3.11.
	@mkdir -p "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/include"
	@ln -sfnr "$(PY_BIN)/python3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/python3.14"
	@ln -sfnr "$(PY_BIN)/python3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/python3.11"
	@ln -sfnr "$(PY_BIN)/python3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/python3"
	@ln -sfnr "$(PY_BIN)/pip3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/pip3.11"
	@ln -sfnr "$(ROOIBOK_SDK)/prebuilt/third_party/python3/$(HOST_TAG_SDK)/include/python3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/include/python3.11"
	@test -e "$(PY_GN)" || { \
	  echo "missing $(PY_GN); expected $(PY_BIN)/python3.14 (ROOIBOK_SDK=$(ROOIBOK_SDK))"; \
	  exit 1; }
	@for extra in zoneinfo ucd tzres fonts; do \
	  if [ -d "$(ROOIBOK_SDK)/prebuilt/third_party/$$extra" ]; then \
	    rm -f "$(SRCROOT)/prebuilt/third_party/$$extra"; \
	    ln -sfnr "$(ROOIBOK_SDK)/prebuilt/third_party/$$extra" \
	      "$(SRCROOT)/prebuilt/third_party/$$extra"; \
	  fi; \
	done
	@if [ -d "$(ROOIBOK_SDK)/prebuilt/third_party/sysroot/linux" ]; then \
	  mkdir -p "$(SRCROOT)/prebuilt/third_party/sysroot"; \
	  rm -f "$(SRCROOT)/prebuilt/third_party/sysroot/linux"; \
	  ln -sfnr "$(ROOIBOK_SDK)/prebuilt/third_party/sysroot/linux" \
	    "$(SRCROOT)/prebuilt/third_party/sysroot/linux"; \
	fi
	@if [ -d "$(ROOIBOK_SDK)/prebuilt/tools/buildidtool/$(HOST_TAG_SDK)" ]; then \
	  mkdir -p "$(SRCROOT)/prebuilt/tools/buildidtool"; \
	  rm -f "$(SRCROOT)/prebuilt/tools/buildidtool/$(HOST_TAG_GN)"; \
	  ln -sfnr "$(ROOIBOK_SDK)/prebuilt/tools/buildidtool/$(HOST_TAG_SDK)" \
	    "$(SRCROOT)/prebuilt/tools/buildidtool/$(HOST_TAG_GN)"; \
	fi
	@printf '%s\n' "$(SDK_REL)" > "$(OUT)/.prebuilt.stamp"

$(OUT)/.prebuilt.stamp: $(OUT)/.srcroot.stamp Makefile
	@$(MAKE) --no-print-directory prebuilt-links

third-party-links: | $(OUT)
	@mkdir -p "$(SRCROOT)/third_party"
	@for n in "$(ROOIBOK_SDK)/third_party/"* "$(ROOIBOK_SDK)/third_party/".[!.]*; do \
	  [ -e "$$n" ] || continue; \
	  base=$${n##*/}; \
	  rm -rf "$(SRCROOT)/third_party/$$base"; \
	  ln -sfnr "$$n" "$(SRCROOT)/third_party/$$base"; \
	done
	@touch "$(OUT)/.third_party.stamp"

$(OUT)/.third_party.stamp: $(OUT)/.srcroot.stamp
	@$(MAKE) --no-print-directory third-party-links

# LK bootloader: lkboot as BL33, plus TFA BL31 (and Trusty BL32 on qemu).
# Objects stay under out/<board>/lk/build-<project>/; installed names match
# lk/its/*.its. Rockchip SPL wants the packed FIT (lk.img), not raw lk.bin.
lk:
	@echo "<== building lk bootloader"
	@mkdir -p "$(LK_OUT)"
	@$(MAKE) -C "$(LK_DIR)" -j$(JOBS) \
	  PROJECT=$(LK_PROJECT) \
	  BUILDROOT="$(LK_OUT)" \
	  TOOLCHAIN_PREFIX="$(LK_GCC)"
	@cp -f "$(LK_OUT)/build-$(LK_PROJECT)/lk.bin" "$(LK_BIN)"
	@cp -f "$(LK_OUT)/build-$(LK_PROJECT)/lk.elf" "$(LK_OUT)/lk.elf"
ifneq ($(LK_TEE_PROJECT),)
	@$(MAKE) -C "$(LK_DIR)" -j$(JOBS) \
	  PROJECT=$(LK_TEE_PROJECT) \
	  BUILDROOT="$(LK_OUT)" \
	  TOOLCHAIN_PREFIX="$(LK_GCC)"
	@cp -f "$(LK_OUT)/build-$(LK_TEE_PROJECT)/lk.bin" "$(LK_OUT)/lk-tee.bin"
endif
	@$(MAKE) -C "$(LK_DIR)/tfa" -j$(JOBS) \
	  PLAT=$(TFA_PLAT) \
	  RK_BOARD=$(BOARD) \
	  CROSS_COMPILE="$(LK_GCC)" \
	  BUILD_BASE="$(LK_OUT)/tfa" \
	  ENABLE_LTO=0 $(TFA_FLAGS) \
	  bl31
ifeq ($(LK_BL31),bin)
	@cp -f "$(TFA_BUILD)/bl31.bin" "$(LK_OUT)/bl31.bin"
	@sed \
	  -e 's|/incbin/("[^"]*bl31.bin")|/incbin/("bl31.bin")|' \
	  -e 's|/incbin/("[^"]*lk-tee.bin")|/incbin/("lk-tee.bin")|' \
	  -e 's|/incbin/("[^"]*lk.bin")|/incbin/("lk.bin")|' \
	  "$(LK_ITS)" > "$(LK_OUT)/lk.its"
else
	@test -f "$(LK_OUT)/build-$(LK_PROJECT)/platform/rockchip/rk.dtb" || { \
	  echo "missing rk.dtb (board DTS not found while building $(LK_PROJECT))"; exit 1; }
	@cp -f "$(LK_OUT)/build-$(LK_PROJECT)/platform/rockchip/rk.dtb" "$(LK_OUT)/rk.dtb"
	@test -f "$(TFA_BUILD)/bl31/bl31.elf" || { echo "missing $(TFA_BUILD)/bl31/bl31.elf"; exit 1; }
	@"$(LK_DIR)/scripts/split-bl31.sh" \
	  "$(TFA_BUILD)/bl31/bl31.elf" "$(LK_OUT)" "$(LK_ITS)" "$(LK_OUT)/lk.its"
endif
	@command -v mkimage >/dev/null || { echo "mkimage not found. Install: apt install u-boot-tools"; exit 1; }
	@command -v dtc >/dev/null || { echo "dtc not found. Install: apt install device-tree-compiler"; exit 1; }
	@mkimage -f "$(LK_OUT)/lk.its" "$(LK_IMG)"

# Maskrom/Loader: GPT + SPL from lk/boards/<board>/, lk.img to uboot LBA 0x4000,
# rooibok.img to GPT `rooibok`. Guest FITs if present. Does not build.
flash:
	@echo "flashing all built to $(BOARD)"
	@test "$(LK_FLASH)" = 1 || { echo "BOARD=$(BOARD) has no flash path"; exit 1; }
	@test -f "$(LK_IMG)" || { echo "missing $(LK_IMG); run make BOARD=$(BOARD)"; exit 1; }
	@test -f "$(ROOIBOK_IMG)" || { echo "missing $(ROOIBOK_IMG); run make BOARD=$(BOARD)"; exit 1; }
	@BOARD=$(BOARD) OUTDIR="$(LK_OUT)" ROOIBOK="$(ROOIBOK_IMG)" \
	  "$(LK_DIR)/boards/flash.sh"

# FIT of boot-shim + fuchsia.zbi. mkimage -E keeps payloads outside the FDT
# (the ZBI is tens of MiB). /incbin/ is resolved relative to the ITS, so the
# generated ITS sits next to the product files. Load addrs follow lkboot.
img: ninja
	@echo "<== generating rooibok.img"
	@test -f "$(BOOT_SHIM)" || { echo "missing $(BOOT_SHIM); run make BOARD=$(BOARD)"; exit 1; }
	@test -f "$(FUCHSIA_ZBI)" || { echo "missing $(FUCHSIA_ZBI); run make BOARD=$(BOARD)"; exit 1; }
	@command -v mkimage >/dev/null || { echo "mkimage not found. Install: apt install u-boot-tools"; exit 1; }
	@command -v dtc >/dev/null || { echo "dtc not found. Install: apt install device-tree-compiler"; exit 1; }
	@sed -e 's/load = <0x04000000>;/load = <$(FIT_KERNEL_LOAD)>;/' \
	     -e 's/entry = <0x04000000>;/entry = <$(FIT_KERNEL_LOAD)>;/' \
	     -e 's/load = <0x0a200000>;/load = <$(FIT_RAMDISK_LOAD)>;/' \
	     "$(ITS_SRC)" > "$(SYSTEM_A)/rooibok.its"
	@mkimage -E -f "$(SYSTEM_A)/rooibok.its" "$(ROOIBOK_IMG)"

# Boot the assembled product: Linux arm64 boot shim as -kernel, fuchsia.zbi as
# -initrd, and fxfs.blk as virtio-blk. snapshot=on keeps the built disk clean.
qemu: ninja
	@echo "<== booting Rooibok on QEMU"
	@test "$(QEMU_RUN)" = 1 || { echo "BOARD=$(BOARD) has no qemu run path"; exit 1; }
	@test -x "$(QEMU_BIN)" || { echo "missing $(QEMU_BIN)"; exit 1; }
	@test -f "$(BOOT_SHIM)" || { echo "missing $(BOOT_SHIM); run make BOARD=$(BOARD)"; exit 1; }
	@test -f "$(FUCHSIA_ZBI)" || { echo "missing $(FUCHSIA_ZBI); run make BOARD=$(BOARD)"; exit 1; }
	@test -f "$(FXFS_BLK)" || { echo "missing $(FXFS_BLK); run make BOARD=$(BOARD)"; exit 1; }
	@$(QEMU_BIN) \
	  -machine "$(QEMU_MACHINE)" \
	  -cpu "$(QEMU_CPU)" \
	  -m "$(QEMU_MEM)" \
	  -smp "$(QEMU_SMP)" \
	  -nographic \
	  -vga none \
	  -netdev user,id=net0 \
	  -device virtio-net-pci,netdev=net0,romfile= \
	  -device virtio-rng-pci \
	  -object iothread,id=iothread-maindisk \
	  -drive id=maindisk,file="$(FXFS_BLK)",format=raw,if=none,cache=unsafe,aio=threads,snapshot=on \
	  -device virtio-blk-pci,drive=maindisk,iothread=iothread-maindisk \
	  -no-reboot \
	  -kernel "$(BOOT_SHIM)" \
	  -initrd "$(FUCHSIA_ZBI)"

clean:
	@echo "<== clean all built"
	@rm -rf out

tags:
	@echo "<== generating ctags"
	@ctags --languages=Asm,c,c++ -R zircon src

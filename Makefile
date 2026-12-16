# Rooibok OS build. LK (bootloader) is wired later.
#
#   export ROOIBOK_SDK=/path/to/rooibok-sdk
#   make BOARD=qemu
#   make qemu              # build the product and boot it in QEMU
#   make BOARD=kedge2
#   make BOARD=zero3w
#
# Does not put SDK files or symlinks in the source tree. GN sees
# $ROOIBOK_SDK via a generated view under out/<board>/srcroot/.

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BOARD ?= qemu
PRODUCT ?= rooibok
JOBS ?= $(shell nproc 2>/dev/null || echo 8)

ifeq ($(origin ROOIBOK_SDK),undefined)
  ifneq ($(wildcard $(ROOT)/../rooibok-sdk/prebuilt/third_party/gn),)
    ROOIBOK_SDK := $(abspath $(ROOT)/../rooibok-sdk)
  endif
endif

ifeq ($(ROOIBOK_SDK),)
  $(error set ROOIBOK_SDK to the SDK tree (prebuilt/ + third_party/))
endif

ifeq ($(filter $(BOARD),qemu kedge2 zero3w),)
  $(error BOARD must be qemu, kedge2, or zero3w (got '$(BOARD)'))
endif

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
  RUST_INCREMENTAL := $(OUT)/.rust-incremental
endif

GN_BIN    := $(ROOIBOK_SDK)/prebuilt/third_party/gn/$(HOST_TAG_SDK)/gn
NINJA_BIN := $(ROOIBOK_SDK)/prebuilt/third_party/ninja/$(HOST_TAG_SDK)/ninja
CLANG_BIN := $(ROOIBOK_SDK)/prebuilt/third_party/clang/$(HOST_TAG_SDK)/bin
PY_BIN    := $(ROOIBOK_SDK)/prebuilt/third_party/python3/$(HOST_TAG_SDK)/bin
RUST_HOST := $(ROOIBOK_SDK)/prebuilt/third_party/rust/host/$(HOST_TAG_SDK)

ifeq ($(BOARD),qemu)
  BOARD_GNI := //boards/rooibok-qemu-arm64.gni
else
  BOARD_GNI := //boards/arm64.gni
endif
PRODUCT_GNI := //products/$(PRODUCT).gni

QEMU_BIN := $(ROOIBOK_SDK)/prebuilt/third_party/qemu/$(HOST_TAG_SDK)/bin/qemu-system-aarch64
SYSTEM_A := $(OUT)/obj/build/images/fuchsia/product_bundle/system_a
QEMU_KERNEL := $(SYSTEM_A)/linux-arm64-boot-shim.bin
FUCHSIA_ZBI := $(SYSTEM_A)/fuchsia.zbi
FXFS_BLK := $(SYSTEM_A)/fxfs.blk

.PHONY: all gen ninja qemu clean help
all: ninja

help:
	@echo "make BOARD=qemu|kedge2|zero3w [PRODUCT=rooibok] [JOBS=N]"
	@echo "make qemu   # boot the assembled product in QEMU (BOARD=qemu)"
	@echo "  RUST_INCREMENTAL=1  # rustc incremental cache under out/<board>/"
	@echo "  ROOIBOK_SDK=$(ROOIBOK_SDK)"
	@echo "  out: $(OUT)"

gen: $(NINJA)

ninja: $(NINJA)
	@$(NINJA_BIN) -C $(OUT) -j$(JOBS)

$(NINJA): $(ARGS_GN) $(OUT)/.srcroot.stamp $(OUT)/.prebuilt.stamp $(OUT)/.third_party.stamp
	@$(GN_BIN) gen $(OUT) --root=$(SRCROOT)
	@# GN's regenerator depfile often omits the trailing newline ninja needs.
	@if [ -f "$(OUT)/build.ninja.d" ] && [ "$$(tail -c1 "$(OUT)/build.ninja.d")" != "" ]; then \
	  echo >> "$(OUT)/build.ninja.d"; \
	fi

$(ARGS_GN): Makefile | $(OUT)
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
	  $(if $(filter qemu,$(BOARD)),, \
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
# Links live only under out/, not in the checkout.
$(OUT)/.srcroot.stamp: Makefile | $(OUT)
	@mkdir -p $(SRCROOT)
	@for n in \
	    .clang-format .clang-tidy .editorconfig \
	    analysis_options.yaml pyproject.toml pyrightconfig.json \
	    rustfmt.toml LICENSE README.md \
	    boards build bundles products \
	    scripts sdk src tools zircon; do \
	  [ -e "$(ROOT)/$$n" ] || continue; \
	  rm -rf "$(SRCROOT)/$$n"; \
	  ln -s "$(ROOT)/$$n" "$(SRCROOT)/$$n"; \
	done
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
	@mkdir -p "$(SRCROOT)/build/info/jiri_generated"
	@printf '%s\n' '0000000000000000000000000000000000000000' \
	  > "$(SRCROOT)/build/info/jiri_generated/integration_daily_commit_hash.txt"
	@date -u +%s \
	  > "$(SRCROOT)/build/info/jiri_generated/integration_daily_commit_stamp.txt"
	@date -u +%s \
	  > "$(SRCROOT)/build/info/jiri_generated/integration_commit_stamp.txt"
	@printf '%s\n' '0000000000000000000000000000000000000000' \
	  > "$(SRCROOT)/build/info/jiri_generated/integration_commit_hash.txt"
	@printf '%s\n' '<snapshot/>' > "$(SRCROOT)/.jiri_root/update_history/latest"
	@if [ ! -f "$(SRCROOT)/docs/gen/boot-options.md" ] && \
	   [ -f "$(ROOT)/../fuchsia/docs/gen/boot-options.md" ]; then \
	  cp -a "$(ROOT)/../fuchsia/docs/gen/boot-options.md" \
	    "$(SRCROOT)/docs/gen/boot-options.md"; \
	fi
	@touch $@

$(OUT)/.prebuilt.stamp: $(OUT)/.srcroot.stamp
	@mkdir -p $(SRCROOT)/prebuilt/third_party $(SRCROOT)/prebuilt/tools
	@# Host-tag alias linux-amd64 -> linux-x64 for each SDK prebuilt.
	@for p in clang gn ninja go qemu jq rust_bindgen gcc llvm; do \
	  src="$(ROOIBOK_SDK)/prebuilt/third_party/$$p/$(HOST_TAG_SDK)"; \
	  dst="$(SRCROOT)/prebuilt/third_party/$$p"; \
	  if [ -e "$$src" ]; then \
	    mkdir -p "$$dst"; \
	    rm -f "$$dst/$(HOST_TAG_GN)"; \
	    ln -s "$$src" "$$dst/$(HOST_TAG_GN)"; \
	  fi; \
	done
	@# gcc also ships linux-x64 in the SDK; prefer that if present.
	@if [ -d "$(ROOIBOK_SDK)/prebuilt/third_party/gcc/$(HOST_TAG_GN)" ]; then \
	  rm -f "$(SRCROOT)/prebuilt/third_party/gcc/$(HOST_TAG_GN)"; \
	  ln -s "$(ROOIBOK_SDK)/prebuilt/third_party/gcc/$(HOST_TAG_GN)" \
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
	 ln -sfn "$(RUST_HOST)/.versions" "$$rust_prefix/.versions"; \
	 ln -sfn "$$rust_fuch/lib/runtime.json" "$$rust_prefix/lib/runtime.json"; \
	 if [ -d "$$rust_fuch/lib/dist" ]; then \
	   ln -sfn "$$rust_fuch/lib/dist" "$$rust_prefix/lib/dist"; \
	 fi; \
	 for so in "$(RUST_HOST)/lib/"*.so; do \
	   [ -e "$$so" ] || continue; \
	   ln -sfn "$$so" "$$rust_prefix/lib/$$(basename "$$so")"; \
	 done; \
	 if [ -d "$(RUST_HOST)/lib/rustlib/src" ]; then \
	   ln -sfn "$(RUST_HOST)/lib/rustlib/src" "$$rust_prefix/lib/rustlib/src"; \
	 fi; \
	 for t in "$$rust_fuch/lib/rustlib/"*; do \
	   [ -e "$$t" ] || continue; \
	   ln -sfn "$$t" "$$rust_prefix/lib/rustlib/$$(basename "$$t")"; \
	 done; \
	 for t in x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu; do \
	   src="$(ROOIBOK_SDK)/prebuilt/third_party/rust/target/$$t/lib/rustlib/$$t"; \
	   if [ -d "$$src" ]; then \
	     ln -sfn "$$src" "$$rust_prefix/lib/rustlib/$$t"; \
	   fi; \
	 done; \
	 for tool in rustc rustdoc; do \
	   { echo '#!/bin/sh'; \
	     echo 'SYSROOT=$$(CDPATH= cd -- "$$(dirname "$$0")/.." && pwd)'; \
	     echo 'exec "$(RUST_HOST)/bin/'"$$tool"'" --sysroot "$$SYSROOT" "$$@"'; \
	   } > "$$rust_prefix/bin/$$tool"; \
	   chmod +x "$$rust_prefix/bin/$$tool"; \
	 done; \
	 for tool in "$(RUST_HOST)/bin/"*; do \
	   base=$$(basename "$$tool"); \
	   [ -e "$$rust_prefix/bin/$$base" ] && continue; \
	   ln -sfn "$$tool" "$$rust_prefix/bin/$$base"; \
	 done
	@# Python: SDK is 3.14, GN looks for python3.11.
	@mkdir -p "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/include"
	@ln -sfn "$(PY_BIN)/python3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/python3.14"
	@ln -sfn "$(PY_BIN)/python3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/python3.11"
	@ln -sfn "$(PY_BIN)/python3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/python3"
	@ln -sfn "$(PY_BIN)/pip3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/bin/pip3.11"
	@ln -sfn "$(ROOIBOK_SDK)/prebuilt/third_party/python3/$(HOST_TAG_SDK)/include/python3.14" \
	  "$(SRCROOT)/prebuilt/third_party/python3/$(HOST_TAG_GN)/include/python3.11"
	@for extra in zoneinfo ucd tzres fonts; do \
	  if [ -d "$(ROOIBOK_SDK)/prebuilt/third_party/$$extra" ]; then \
	    rm -f "$(SRCROOT)/prebuilt/third_party/$$extra"; \
	    ln -s "$(ROOIBOK_SDK)/prebuilt/third_party/$$extra" \
	      "$(SRCROOT)/prebuilt/third_party/$$extra"; \
	  fi; \
	done
	@if [ -d "$(ROOIBOK_SDK)/prebuilt/third_party/sysroot/linux" ]; then \
	  mkdir -p "$(SRCROOT)/prebuilt/third_party/sysroot"; \
	  rm -f "$(SRCROOT)/prebuilt/third_party/sysroot/linux"; \
	  ln -s "$(ROOIBOK_SDK)/prebuilt/third_party/sysroot/linux" \
	    "$(SRCROOT)/prebuilt/third_party/sysroot/linux"; \
	fi
	@if [ -d "$(ROOIBOK_SDK)/prebuilt/tools/buildidtool/$(HOST_TAG_SDK)" ]; then \
	  mkdir -p "$(SRCROOT)/prebuilt/tools/buildidtool"; \
	  rm -f "$(SRCROOT)/prebuilt/tools/buildidtool/$(HOST_TAG_GN)"; \
	  ln -s "$(ROOIBOK_SDK)/prebuilt/tools/buildidtool/$(HOST_TAG_SDK)" \
	    "$(SRCROOT)/prebuilt/tools/buildidtool/$(HOST_TAG_GN)"; \
	fi
	@touch $@

$(OUT)/.third_party.stamp: $(OUT)/.srcroot.stamp
	@mkdir -p "$(SRCROOT)/third_party"
	@for n in "$(ROOIBOK_SDK)/third_party/"* "$(ROOIBOK_SDK)/third_party/".[!.]*; do \
	  [ -e "$$n" ] || continue; \
	  base=$${n##*/}; \
	  rm -rf "$(SRCROOT)/third_party/$$base"; \
	  ln -s "$$n" "$(SRCROOT)/third_party/$$base"; \
	done
	@touch $@

# Boot the assembled product: Linux arm64 boot shim as -kernel, fuchsia.zbi as
# -initrd, and fxfs.blk as virtio-blk. snapshot=on keeps the built disk clean.
qemu: ninja
	@test "$(BOARD)" = qemu || { echo "make qemu requires BOARD=qemu"; exit 1; }
	@test -x "$(QEMU_BIN)" || { echo "missing $(QEMU_BIN)"; exit 1; }
	@test -f "$(QEMU_KERNEL)" || { echo "missing $(QEMU_KERNEL); run make BOARD=qemu"; exit 1; }
	@test -f "$(FUCHSIA_ZBI)" || { echo "missing $(FUCHSIA_ZBI); run make BOARD=qemu"; exit 1; }
	@test -f "$(FXFS_BLK)" || { echo "missing $(FXFS_BLK); run make BOARD=qemu"; exit 1; }
	@$(QEMU_BIN) \
	  -machine virt-9.2,highmem-ecam=off,gic-version=3,virtualization=true \
	  -cpu max \
	  -m 4096 \
	  -smp 4 \
	  -nographic \
	  -vga none \
	  -netdev user,id=net0 \
	  -device virtio-net-pci,netdev=net0,romfile= \
	  -device virtio-rng-pci \
	  -object iothread,id=iothread-maindisk \
	  -drive id=maindisk,file="$(FXFS_BLK)",format=raw,if=none,cache=unsafe,aio=threads,snapshot=on \
	  -device virtio-blk-pci,drive=maindisk,iothread=iothread-maindisk \
	  -no-reboot \
	  -kernel "$(QEMU_KERNEL)" \
	  -initrd "$(FUCHSIA_ZBI)"

clean:
	@rm -rf "$(OUT)"

# `make BOARD=qemu` product image (rooibok virt)

## Goal

Build `PRODUCT=rooibok` for `BOARD=qemu` until ninja produces `out/qemu/fuchsia.zbi`, then `make qemu` can boot the product image (not kernel-only).

Constraints:

- SDK is `$ROOIBOK_SDK` (`/media/zeus/neutrino/flowstate/rooibok-sdk`) only. No SDK dumps/symlinks in the Rooibok tree.
- Overlays live in SDK `third_party`.
- Keep Rooibok small. Product name `rooibok`.
- Exclude multimedia (camera, UI, audio, display, graphics, media, fonts).
- Networking/netstack opt-out: `NetworkingConfig::Disabled`. Future VM wifi can do the job.
- LK/bootloader later.
- Ignore leftover Gitiles pins except `bazel_vendor`.

## What is already done

### Product / assembly

- Standard/eng virt product, no netstack.
- `networking = "disabled"`, mdns wired service off.
- AIB omit globs for network/mdns/netstack/socket-proxy/usb_cdc/f2fs extras.
- virt CML `#network` / `#vulkan_loader` offers marked `source_availability: unknown`.
- virtio-net removed from `boards/emulation/virtio-headless/BUILD.gn`.
- Nested `connectivity` GN scopes dropped from `products/rooibok/BUILD.gn`.
- Default ninja deps remain `//build/images:main_assembly`, kernel, `linux-arm64-boot-shim`.

### SDK overlays that must stay in `rooibok-sdk` (not Rooibok)

| Area | Where | What |
|---|---|---|
| csv 1.4 / serde_core | `third_party/rust_crates/BUILD.gn` | `:serde_core-v1_0_228` |
| prettytable | SDK fork | edition 2018, `pub use csv::{...}` |
| notify | SDK `forks/notify` | Fuchsia 5.2.0 (v8.bak kept) |
| tuf | vendor `tuf-0.3.0-beta14` | `(bool, Result<TargetDescription>)` on `f.await` |
| cobalt-client rust | `third_party/cobalt/src/lib/client/rust` | real `rustc_library` + `AsEventCode` / `AsEventCodes` including tuples `(A,B)` … `(A,B,C,D,E)` |
| libsparse headers | `third_party/android/platform/system/core/libsparse/` | `sparse_format.h`, `sparse_defs.h` (dir was empty) |
| rust libstd SOLINK | Makefile rust overlay | `ln -sfn $rust_fuch/lib/dist` → overlay `lib/dist` (`libstd-*.so`) |
| metrics_registry | `third_party/cobalt/metrics_registry.gni` | rustc_library named `_registry_name` (not `_rustlib`); shared stub crate |

### Rooibok source compile fixes (this tree)

- `src/storage/fxfs/src/main.rs`: `#![recursion_limit = "512"]` + `#![allow(recursion_depth_exceeding_limit)]` (ThinLTO Send/Spawnable overflow).
- `zircon/system/ulib/zxtest/c-wrappers.cc`: unused `error_message` local removed.
- `src/storage/lib/fs_management/cpp/fsck.cc`: unused `device_path_str` removed.
- `sdk/lib/fidl/hlcpp/include/lib/fidl/cpp/coding_traits.h`: `std::vector<bool>` encode/decode uses iterator overloads (`if constexpr` bool), not `&*it`.
- `src/devices/spmi/bin/spmi-ctl/spmi-ctl-impl.cc`: `#include <sstream>`.
- `src/storage/lib/paver/nelson.cc`: unused `partitions` vector in `GetBootloaderPartitionClient`.
- `src/virtualization/bin/vmm/pci.cc`: `[[fallthrough]]` after unimplemented capability read.
- `src/virtualization/bin/vmm/arch/arm64/gic_distributor.cc`: `cpu_mask` via `static_cast<uint8_t>(~(1u << id))` (no int→uint8_t conversion).
- `sdk/lib/diagnostics/reader/cpp/{inspect,logs}.cc`: unused `val` locals removed.

### Cobalt metrics stubs (SDK) — in progress, last edit was mid-rewrite

Files:

- `rooibok-sdk/third_party/cobalt/metrics_registry.gni`
  - `_rustlib` crate `name = _registry_name` (so rustc `--extern cobalt_sw_delivery_registry=...`).
  - `disable_clippy`, `disable_rustdoc`, drop `allow_unused_results` (visibility).
  - `write_file` `${target_gen_dir}/${_registry_name}.cb.h` with `namespace X = cobalt_metrics_stub;`.
  - `source_set("${_registry_name}_cc")` for `generate_cc`.
- `rooibok-sdk/third_party/cobalt/metrics_registry_stub.rs` — fat stub: all used `*_METRIC_ID` consts + 127 `dim_enum!` types sharing one variant list. Compiles; omaha-client + pkg-resolver rustlibs succeeded after tuple `AsEventCodes`.
- `rooibok-sdk/third_party/cobalt/metrics_registry_stub_body.h` — C++ counterpart. **Last rewrite** put each enum in `namespace ${enum}_ns` so unscoped enumerators do not collide. Not yet proven by a successful `system_metrics_daemon.cc` compile.
- `rooibok-sdk/third_party/cobalt/src/public/lib/clock_interfaces.h` — `SteadyClockInterface` / `ValidatedClockInterface`.
- `rooibok-sdk/third_party/cobalt/src/lib/client/cpp/buckets_config.h` — `IntegerBuckets` / `LinearIntegerBuckets` / `IntegerBucketConfig::CreateFromProto` + `BucketIndex`.
- Still missing at last fail: `third_party/cobalt/src/public/lib/http_client.h` (include from `src/cobalt/bin/utils/fuchsia_http_client.h`).

### Build progress snapshot

Last completed ninja was past ~[5600/8164]. Known good:

- virtio_block.so / nvme.so / ahci.so SOLINK+COPY (libstd dist overlay).
- fxfs, blobfs, minfs, f2fs link.
- omaha-client + pkg-resolver rust libs.
- pci.cc, gic_distributor.cc, diagnostics inspect/logs unused-var.

`out/qemu/fuchsia.zbi` **does not exist yet**. Do not `make qemu` until it does.

## What is left

1. **Finish cobalt C++ stubs** so `system_metrics_daemon.cc` and `fuchsia_http_client.cc` compile:
   - Prove `metrics_registry_stub_body.h` after the unique-namespace rewrite (or flatten if the macro/namespace form still explodes).
   - Add `http_client.h` (and anything it pulls: HTTP request/response types used by `fuchsia_http_client`).
   - `.cb.h` include path: generated as `gen/src/cobalt/bin/system-metrics/metrics_registry.cb.h`; daemon includes `"src/cobalt/bin/system-metrics/metrics_registry.cb.h"` — GN include dirs must cover `$target_gen_dir` (source_set `public` header in gen dir usually needs `include_dirs = [ target_gen_dir ]` or public_configs). If the next error is “file not found” for `.cb.h`, add that.
   - C++ consumers use unscoped enumerators (`Uptime::Up`, `T::Idle`). Enums must be unscoped inside a unique namespace, then `using Type = Type_ns::Type`.
2. Keep `make BOARD=qemu` until ninja succeeds or the next real error.
3. Only then smoke `make qemu`.

## Why it stopped

User asked to save. Last ninja fail before the C++ stub rewrite:

- `fuchsia_http_client.h`: missing `third_party/cobalt/src/public/lib/http_client.h`.
- `system_metrics_daemon.cc`: `metrics_registry_stub_body.h` macro form was invalid C++ (`COBALT_STUB_ENUM` backslash continuation / `name##_ns` in a `#define` that also listed enumerators). Header was rewritten to explicit per-enum namespaces; **not rebuilt**.

## How to resume

```
export ROOIBOK_SDK=/media/zeus/neutrino/flowstate/rooibok-sdk
cd /media/zeus/neutrino/flowstate/rooibok
make BOARD=qemu
```

Fix the next missing cobalt C++ header / `.cb.h` include, do not stop until `out/qemu/fuchsia.zbi` or a new class of error.

# Rust in Rooibok

Prev: [../README.md](../README.md). Hub: [rooibok.md](rooibok.md). Next: [../bin/guest/README.md](../bin/guest/README.md).

Rust is used for user-space virtualization tools and out-of-process virtio devices.
The VMM itself and the production guest manager are still C++.
Rust never talks to the hypervisor syscalls directly; it talks FIDL, and the C++ VMM talks to Zircon.

Rooibok-specific Rust is gated with `#[cfg(rooibok)]` plus a GN `config()` that sets `rustflags = [ "--cfg=rooibok" ]`. Do not put `rustflags` on `rustc_binary`; that template does not forward them. Today that gate is used in `src/storage/fshost`, not in the virtualization tree.

## Where Rust lives

| Path | Role |
|------|------|
| `bin/guest` (`rbk`) | Host CLI. Connects to a guest manager over FIDL. |
| `lib/cli`, `lib/cli/args` | Shared CLI logic and guest-type routing. |
| `bin/guest_manager_rs` | WIP Rust rewrite of guest manager. Debian package only, `testonly`. |
| `bin/vmm_launcher` | Spawns VMM children and forwards `GuestLifecycle`. Unused by production `rooibok_vmm`. |
| `bin/vmm/device/virtio_*` | Out-of-process virtio devices (block, console, balloon, vsock, rng, input, mem, sound, net). |
| `lib/virtio-device` | Descriptor-ring helpers (device side only). |
| `lib/machina-virtio-device` | FIDL + trap + guest-memory wrappers for those devices. |
| `lib/qcow` | QCOW image reader, used by virtio-block. |
| `tests/*_test_util` | Guest-side helpers for virtio tests. |

Production guest control is C++:

- `bin/guest_manager` → package `rooibok_vmm`
- `bin/vmm` → child `vmm-uos` / `vmm-aibox`
- `bin/rbk/` → Rooibok VMM extras (bootloader, virtio-mmio, IVC)

`guest_manager_rs` is the same FIDL shape as the C++ manager, not the manager Rooibok currently boots.

## Stack

```
  rbk / guest CLI          (Rust)
           |
           |  fuchsia.virtualization.GuestManager
           |  (DebianGuestManager / ZirconGuestManager /
           |   TerminaGuestManager / GuestManager.uos / .aibox)
           v
  guest manager            (C++ production, or guest_manager_rs)
           |
           |  fuchsia.virtualization.GuestLifecycle
           v
  vmm                      (C++)
           |
           |  fuchsia.virtualization.hardware.Virtio*
           v
  virtio-* devices         (mostly Rust)
           |
           |  zx_guest_create / zx_vcpu_create /
           |  zx_guest_set_trap / zx_vcpu_enter
           v
  Zircon hypervisor
```

The guest manager never holds a `zx::guest`. It holds a FIDL channel to the VMM.
The VMM holds the guest, VMAR, and VCPUs. Virtio devices get a guest handle long enough to install a trap, plus the guest-memory VMO and an interrupt event.

## FIDL

Defined under `sdk/fidl/`:

- `fuchsia.virtualization` — control plane
  - `guest_manager.fidl` — `GuestManager` (`Launch`, `ForceShutdown`, `Connect`, `GetInfo`)
  - `guest.fidl` — `GuestLifecycle` (`Create`, `Bind`, `Run`, `Stop`) and `Guest` (console, serial, vsock, balloon, mem)
  - `guest_config.fidl` — `GuestConfig` (kernel files, memory, virtio flags, block/net specs)
- `fuchsia.virtualization.hardware` — VMM ↔ device
  - `device.fidl` — `VirtioDevice` plus `VirtioBlock`, `VirtioConsole`, …

Bindings: GN target `//sdk/fidl/fuchsia.virtualization:fuchsia.virtualization_rust` becomes crate `fidl_fuchsia_virtualization`.

### GuestManager

Client (`rbk`) sends a `GuestConfig` and a `server_end:Guest`. The manager merges that with the guest package config, then:

1. `GuestLifecycle.Create(config)`
2. `GuestLifecycle.Bind(controller)` — hands the `Guest` channel through to the VMM
3. `GuestLifecycle.Run()` — returns when the guest stops

`Connect` is the same `Bind` for an already-running guest.
`ForceShutdown` is `GuestLifecycle.Stop`.
`GetInfo` is local state plus optional `fuchsia.net.interfaces.State`.

### GuestLifecycle / Guest

Implemented by C++ `vmm::VmmController` (`bin/vmm/vmm_controller.cc`).
`Create` builds devices and loads the kernel. `Run` starts VCPUs. `Guest` is the client API after bind (sockets, balloon controller, vsock endpoint).

### Hardware protocols

Each virtio component exposes e.g. `fuchsia.virtualization.hardware.VirtioBlock`.
`Start` takes `StartInfo`:

- trap (GPA + size)
- optional `zx.Handle:GUEST` (install trap, then drop)
- `zx.Handle:EVENT` (interrupt to the VMM)
- `zx.Handle:VMO` (guest physical memory)

Then `ConfigureQueue` / `Ready` as the guest driver negotiates.

## `guest_manager_rs`

WIP rewrite of `bin/guest_manager`. README: "Work in progress rewrite of guest manager in Rust."

| File | Job |
|------|-----|
| `src/main.rs` | Serve `GuestManager` on `svc`. Connect to `GuestLifecycle`. |
| `src/guest_manager.rs` | Launch / shutdown / connect / info. |
| `src/guest_config.rs` | Parse `data/guest.cfg` JSON into `GuestConfig`. |
| `meta/debian_guest_manager.cml` | Debian-shaped component. Includes C++ `guest_manager.cml`. |

### What it talks to

**Serves**

- `fuchsia.virtualization.GuestManager`, exposed as `fuchsia.virtualization.DebianGuestManager`

**Uses (from included `guest_manager.cml`)**

- `fuchsia.virtualization.GuestLifecycle` from child `#vmm`
- `fuchsia.virtualization.Guest` from `#vmm` (declared; the Rust binary uses lifecycle `Bind` instead)
- directory `pkg` from child `#guest_pkg` at `/guest_pkg`
- `fuchsia.net.interfaces.State` (optional) for `GetInfo` network checks
- `fuchsia.memorypressure.Provider` is in the CML; the Rust manager does not use it. C++ `MemoryPressureHandler` does.

**Kernel syscalls it makes itself**

- `zx_system_get_physmem` / `zx_system_get_num_cpus` for default guest RAM and vCPU count
- `zx::Channel` / `zx::MonotonicInstant` for FIDL and uptime

No `zx_guest_*` / `zx_vcpu_*`. Those stay in the VMM.

**Does not talk to**

- `fuchsia.kernel.HypervisorResource` (offered through to `#vmm`)
- virtio device protocols
- `fuchsia.rooibok.ivc.Hub` (Rooibok C++ manager / VMM only)

### Launch path

```
GuestManager.Launch(user_config, Guest server_end)
  parse /guest_pkg/data/guest.cfg
  merge with user_config
  default memory/cpus; optional default NIC (MAC 02:1a:11:00:01:00, bridged)
  GuestLifecycle.Create(merged)
  GuestLifecycle.Bind(Guest server_end)
  GuestLifecycle.Run()   // parked until the guest stops
```

If the lifecycle channel closes, status becomes `VmmUnexpectedTermination` and it reconnects to `GuestLifecycle` (new VMM instance).

### Component graph (debian_guest_manager_rs)

```
debian_guest_manager_rs
  program: bin/guest_manager_bin
  child guest_pkg  → debian_guest#meta/debian_guest.cm
  child vmm        → #meta/vmm.cm   (from included guest_manager.cml)
       offered HypervisorResource, MmioResource, VmexResource, ...
```

The included CML is written for the C++ manager (`bin/guest_manager` + memory pressure). The Rust component reuses it, so capabilities it does not implement are still routed.

### Versus production `rooibok_vmm`

`bin/guest_manager/meta/rooibok_vmm.cml` is what Rooibok actually runs:

- one process, two `GuestManager` names: `.uos` and `.aibox`
- two VMM children, lifecycle paths `/svc/fuchsia.virtualization.GuestLifecycle.{uos,aibox}`
- guest packages `uos_guest` / `aibox_guest` from bootfs
- `fuchsia.rooibok.ivc.Hub`

`guest_manager_rs` has none of that. CLI routing for uos/aibox still goes to `/bootstrap/rooibok-vmm`.

## CLI → manager

`bin/guest` builds as `rbk` (`output_name = "rbk"`).

`lib/cli/args` maps guest type to manager:

| Guest | Moniker | Protocol |
|-------|---------|----------|
| debian | `/core/debian-guest-manager` | `fuchsia.virtualization.DebianGuestManager` |
| termina | `/core/termina-guest-manager` | `fuchsia.virtualization.TerminaGuestManager` |
| zircon | `/core/zircon-guest-manager` | `fuchsia.virtualization.ZirconGuestManager` |
| uos, aibox | `/bootstrap/rooibok-vmm` | `fuchsia.virtualization.GuestManager.uos` / `.aibox` |

On Fuchsia, `lib/cli/src/platform/fuchsia.rs` does `fdio::service_connect("/svc/<protocol>")`.
After `Launch`, the CLI uses the returned `Guest` for console/serial/vsock/balloon.

## VMM → Zircon

`bin/vmm/guest.cc`:

1. `fuchsia.kernel.HypervisorResource` → hypervisor resource
2. `zx::guest::create` → `zx_guest_create` (guest + guest-physical VMAR)
3. Map guest RAM into that VMAR
4. `zx_guest_set_trap` for MMIO/PIO (virtio, GIC, UART, …)
5. `zx_vcpu_create` / `zx_vcpu_enter` per vCPU (`bin/vmm/vcpu.cc`)

Syscall surface: `zircon/vdso/guest.fidl`, `zircon/vdso/vcpu.fidl`.
Kernel: `zircon/kernel/hypervisor/`.

Rooibok VMM also takes `MmioResource`, `IrqResource`, `IommuResource` for identity-mapped reserved DRAM and in-process devices (`bin/rbk/`).

`vmm.cml` collections (`virtio_block_devices`, …) are where the VMM `CreateChild`s the Rust devices via `fuchsia.component.Realm`.

## VMM → Rust virtio devices

C++ controller (e.g. `bin/vmm/controller/virtio_block.cc`):

1. Create child in the matching collection (`#meta/virtio_block.cm`)
2. Connect `fuchsia.virtualization.hardware.VirtioBlock`
3. `Start(StartInfo, BlockSpec)`
4. Forward queue config / ready

Rust device (e.g. `bin/vmm/device/virtio_block/src/main.rs`):

1. Serve the hardware protocol
2. `machina_virtio_device::from_start_info` — map VMO, install bell trap
3. Walk chains with `virtio-device`
4. Signal the event when the guest needs an IRQ

`virtio-net` is mixed: Rust device plus C++ `GuestEthernet` for `fuchsia.net.virtualization`.

Devices that are Rust binaries today: balloon, block, console, input, mem, rng, sound, vsock, net.
Rooibok also has in-VMM C++ virtio-mmio / console / vsock under `bin/rbk/device/`.

## `vmm_launcher`

Rust helper: expose `GuestLifecycle`, and on each incoming server end `Realm.CreateChild` a VMM into collection `virtual_machine_managers`, then connect the child's `GuestLifecycle`.

Production `rooibok_vmm` does not use it; VMM children are static in the CML.

## What is not Rust

- Guest manager production path (`rooibok_vmm`)
- VMM, PCI, Linux/Zircon loaders, Rooibok bootloader
- Hypervisor and vCPU in Zircon
- AIbox (`bin/aibox`, C++)
- sbase, guest_config C++ parser used by the C++ manager

## Syscalls vs libc

Rust in Rooibok does not talk to the kernel through a POSIX libc ABI. Kernel entry is the Zircon vDSO (`libzircon.so`). libc exists, but only as a POSIX veneer on top of that.

| Path | What it is | Used by Rooibok Rust? |
|------|------------|------------------------|
| Zircon vDSO (`zx_*`) | Real kernel ABI | Yes, via crate `zx` / `zx::sys` |
| FIDL on channels | Messages over `zx_channel_*` | Yes, almost everything in `guest_manager_rs` |
| libc / `std::fs` / fdio | POSIX fds mapped onto `fuchsia.io` FIDL | Yes, only for files and service connect |
| Raw `svc` / `syscall` from app code | Forbidden | No |

`guest_manager_rs` never issues hypervisor syscalls. Those stay in the C++ VMM (`zx_guest_create`, `zx_vcpu_enter`). The Rust manager only reads host RAM/CPU counts from the vDSO, then speaks FIDL.

### Three layers from a Rust process

```
  guest_manager_rs / virtio-* / rbk
           |
     +-----+-----+------------------+
     |           |                  |
  zx crate    FIDL runtime      std / libc / fdio
  (handles)   (messages)        (fds, open, connect)
     |           |                  |
     +-----+-----+------------------+
           |
     zx_sys FFI  (#[link(name = "zircon")])
           |
     libzircon.so  (vDSO, mapped into every process)
           |
     svc #0 / syscall   (only from vDSO code)
           |
     kernel wrapper_* → sys_*
```

**Direct Zircon syscalls (`zx`).** `//sdk/rust/zx` is the typed Rust API. `zx::sys` re-exports `zx_sys`, which zither generates from `zircon/vdso/*.fidl`:

```rust
#[cfg(target_os = "fuchsia")]
#[link(name = "zircon")]
extern {
    pub fn zx_system_get_physmem() -> u64;
    pub fn zx_channel_create(...);
    pub fn zx_guest_create(...);
}
```

That is an ELF link against the vDSO, not against musl/glibc as a kernel interface. The crate also has safe wrappers: `zx::system_get_physmem()` is the same call without `unsafe` at the call site. `guest_manager_rs` bypasses that and calls the FFI itself.

**FIDL (the usual path).** FIDL is not a syscall. It is a codec plus `zx_channel_write` / `zx_channel_read` / `zx_object_wait`. `src/lib/fidl/rust` uses `zx::Channel`. `fuchsia-async` wraps those handles on a port so `Launch` / `Create` / `Run` can be `async`. "Rust talks FIDL to the VMM" still bottoms out in Zircon channel syscalls. The hypervisor is on the other side of that channel, in C++.

**libc / fdio (POSIX veneer).** Fuchsia libc is a userspace library. `open()`, `read()`, `std::fs` do not become Linux syscalls:

```
std::fs / libc open
  → fdio (C)
  → fuchsia.io FIDL on a directory channel
  → zx_channel_*
  → some filesystem component
```

`fdio::service_connect("/svc/...", channel)` (used by `rbk`) is the same idea: name in the process namespace → FIDL open → the channel is bound to a server. The Rust `libc` crate is also used for C types and `memmove`, not as the kernel API.

### What `guest_manager_rs` actually calls

**Direct vDSO (two calls)** in `src/guest_manager.rs`:

- `unsafe { zx::sys::zx_system_get_physmem() }` for default guest RAM
- `unsafe { zx::sys::zx_system_get_num_cpus() }` for default vCPU count

Those are vDSO-only functions (`@vdsocall`). They do not trap into the kernel. The vDSO reads constants the kernel planted in a data page (`zircon/kernel/lib/userabi/vdso/zx_system_get_physmem.cc`, `zx_system_get_num_cpus.cc`). The `unsafe` is only "I am calling C FFI". Safe equivalents already exist: `zx::system_get_physmem()` / `zx::system_get_num_cpus()`.

**Direct vDSO via handles (FIDL plumbing).** `fidl::Channel::create()` → `zx_channel_create`. Waiting on VMM death → `zx_object_wait` / `on_closed`. Uptime → `zx::MonotonicInstant` → `zx_clock_get_monotonic` (also a vDSO call; the fast path does not trap).

**Not syscalls: FIDL protocols.** `GuestManager` (served), `GuestLifecycle` (client → VMM), optional `fuchsia.net.interfaces.State`, `fuchsia.io.File` for kernel image / block files from `/guest_pkg`. `connect_to_protocol::<GuestLifecycleMarker>()` walks the component incoming namespace (fdio + FIDL); further traffic is channel syscalls.

**POSIX-ish file I/O.** Default config uses `std::fs::read_to_string` (`std::fs` → libc → fdio → `fuchsia.io`). Kernel images and disks are opened as FIDL `File` client ends (`fuchsia_fs::file::open_channel_in_namespace`), then stuffed into `GuestConfig` and passed to the VMM. The manager never `mmap`s guest RAM.

**Does not call:** `zx_guest_create` / `zx_guest_set_trap`, `zx_vcpu_create` / `zx_vcpu_enter`, `zx_cprng_draw`, libc `ioctl`, `mmap` of guest memory, or `socket()` as the VM NIC. Those are C++ VMM or Rust virtio devices.

### What other Rooibok Rust does call

The `zx` crate can do hypervisor syscalls. Nothing in `src/rooibok` Rust currently creates a guest; the C++ VMM does. Rust virtio devices do use guest handles they are given.

**Bell traps** (`lib/machina-virtio-device`): `guest.set_trap_bell(...)` is `zx_guest_set_trap(..., ZX_GUEST_TRAP_BELL, ...)`. The kernel later delivers a port packet when the guest writes the notify MMIO. `fuchsia-async` turns that into a `Stream`.

**virtio-rng:** `zx::sys::zx_cprng_draw(ptr, len)`. `zx_cprng_draw` is `@vdsocall`: a userspace loop that calls internal `zx_cprng_draw_once` (real syscall) in 256-byte chunks.

**virtio-block / console / …:** `zx::Vmo` map, `zx::Event` signal, `zx::Port`. Queue walking is ordinary Rust pointer math on the mapped VMO. `virtio-device` links `libc` only for `memmove` on MMIO-ish copies, not for kernel entry.

**`rbk` CLI:** `fdio::service_connect("/svc/fuchsia.virtualization.GuestManager.uos", channel)` then FIDL. No hypervisor.

### How a Fuchsia syscall actually works

Linux: `syscall` instruction with a number; libc is optional.

Zircon: user code is not allowed to issue `svc`/`syscall` from arbitrary PCs. The only legal entry is the vDSO.

**Declaration.** Syscalls are FIDL with `@transport("Syscall")` in `zircon/vdso/*.fidl`. That becomes `zx_guest_create`. `@vdsocall` means "implemented in the vDSO, may or may not trap". `@const` means it only reads vDSO data.

zither emits C declarations (`zircon/syscalls.h`), vDSO stubs (`syscalls-arm64.S`, …), kernel wrappers, and Rust FFI (`zx_sys`).

**User → vDSO → kernel (arm64):**

```
mov x16, #syscall_number
svc #0x0
; CODE_SYSRET_<name>_VIA_<name>:
dsb nsh
isb
brk 0          ; skipped on real return; kills speculative execution
```

x86 is `mov $num, %eax; syscall`.

The kernel checks that the return PC is one of the `CODE_SYSRET_*` symbols inside the process's vDSO mapping (`zircon/kernel/lib/syscalls/syscalls.cc`). A raw `svc` from app `.text` is `ZX_EXCP_POLICY_CODE_BAD_SYSCALL`.

Then `wrapper_guest_create` (generated, copy args from user) → `sys_guest_create` (`zircon/kernel/lib/syscalls/hypervisor.cc`): validate Hypervisor resource, `GuestDispatcher::Create`, install handles in the process.

Handles are integers in the process table, same as in C. Rust `zx::Guest` is `#[repr(transparent)]` over `zx::Handle`.

**Two classes of `zx_*`:**

| Class | Example | Trap? |
|-------|---------|-------|
| `@vdsocall` data | `zx_system_get_physmem`, `zx_system_get_num_cpus` | No, read vDSO data page |
| `@vdsocall` helper | `zx_cprng_draw`, `zx_clock_get_monotonic` | Helper in vDSO; may call a real syscall |
| Kernel syscall | `zx_channel_create`, `zx_guest_create`, `zx_vcpu_enter` | Yes, `svc`/`syscall` |

`guest_manager_rs`'s two explicit `zx::sys::` calls are the first class. Its FIDL traffic is the third.

**Capability, not number.** Knowing the syscall number is not enough. `zx_guest_create` needs a `ZX_RSRC_KIND_SYSTEM` / `ZX_RSRC_SYSTEM_HYPERVISOR_BASE` handle, usually from `fuchsia.kernel.HypervisorResource`. That protocol is offered to the VMM, not to `guest_manager_rs`. A Rust binary that linked `zx::Guest::create` would get `ZX_ERR_ACCESS_DENIED` without that resource.

### libc vs syscall, in this tree

```
                    want POSIX?                 want kernel objects?
                          |                              |
                     libc / std::fs                  zx crate
                          |                              |
                        fdio                        libzircon vDSO
                          |                              |
                    fuchsia.io FIDL                      |
                          +--------------+---------------+
                                         |
                                    zx_channel_* / zx_vmo_* / ...
                                         |
                                      Zircon
```

Rust `std` on Fuchsia: threads/mutexes/TLS → Zircon futex / thread syscalls (via libstd + libc); `File` → fdio; POSIX networking → fdio sockets (not used as the virtio-net data path). Rooibok virtio-net uses FIDL `fuchsia.net.virtualization` plus C++ `GuestEthernet`, not `std::net`.

### Compared with the C++ manager

Same syscalls, different spelling:

| | C++ `guest_manager` | Rust `guest_manager_rs` |
|--|---------------------|-------------------------|
| Host RAM | `zx_system_get_physmem()` from `zircon/syscalls.h` | `zx::sys::zx_system_get_physmem()` |
| CPUs | `zx_system_get_num_cpus()` | `zx::sys::zx_system_get_num_cpus()` |
| FIDL | HLCPP `GuestLifecyclePtr` | `fidl_fuchsia_virtualization` |
| Config file | `files::ReadFileToString` | `std::fs::read_to_string` |
| Hypervisor | no | no |

C++ VMM: `zx::guest::create` → same `zx_guest_create` that Rust `zx::Guest::create` would call. Production just never calls it from Rust.

### Takeaways

1. Rust does not use "its own libc" as the Fuchsia kernel interface. It uses the same vDSO C does.
2. libc is a compatibility layer, used when code wants files, fds, or `memmove`.
3. Zircon syscalls cannot be invoked except through the vDSO. That is a kernel policy, not a Rust limitation.
4. `guest_manager_rs` is a FIDL component. Its only interesting vDSO reads are physmem and CPU count. Guest execution is still C++ + hypervisor syscalls.
5. Rust virtio devices are the opposite: they take a `zx::Guest` and call `zx_guest_set_trap` / VMO map / event signal — real kernel objects, still via `zx`, not libc.

Next: [../bin/guest/README.md](../bin/guest/README.md) (CLI). Production manager (C++): `bin/guest_manager/`. VMM: `bin/vmm/`.

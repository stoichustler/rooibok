# Rooibok Hyper Drivers

Prev: [../guest_manager_rs/README.md](../guest_manager_rs/README.md). Next: [../aibox/README.md](../aibox/README.md). Hub: [../../notes/rooibok.md](../../notes/rooibok.md).

C++ compiled into the VMM (`bin/vmm/BUILD.gn` `lib` sources). Not a separate component.

| File | Job |
|------|-----|
| `bootloader.cc` | Guest boot path |
| `devicetree.cc` | ARM guest DTB |
| `vcpu.cc` | Rooibok vCPU extras |
| `device/virtio_mmio.cc` | virtio-mmio (in-process) |
| `device/virtio_console.cc` | in-VMM console |
| `device/virtio_vsock.cc` | in-VMM vsock |
| `device/ivc_hub.cc` | `fuchsia.rooibok.ivc.Hub` (wired from guest_manager) |
| `device/vmlog.cc` | guest log |

Out-of-process virtio (Rust) is under `../vmm/device/`. Production manager that starts `vmm-uos` / `vmm-aibox`: `../guest_manager/meta/rooibok_vmm.cml`.

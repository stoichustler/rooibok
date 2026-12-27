# Rooibok Hyper Drivers

Host-side helpers for UOS and AIBox guests.

- `bootloader.cc` — load GPT `uos` / `aibox` (FIT) into
  guest DRAM, unpack kernel / ramdisk / DTB, jump to Linux.
- `device/virtio_mmio.cc` — generic virtio-mmio register block.
  Console and vsock are `device/virtio_console.cc` and
  `device/virtio_vsock.cc`.
- `device/ivc_hub.cc` — host splice of UOS/AIBOX vsock (CID 3 ↔ 4).
- `device/vmlog.cc` — host consumer of the ring in the last 1 MiB of the guest
  DRAM aperture. Linux can write the ring; the old guest-LK producer is gone.
  Lines go to syslog and `/data/vm_uos.log` / `/data/vm_aibox.log`.

Host DTB `reserved-memory` holds UOS (`0x20000000`, 256 MiB) and AIBox
(`0x30000000` plus `0x100000000`, skipping RK3588 MMIO) out of the host
PMM. `Guest::InitResvGuestDram` identity-maps each bank (GPA = HPA) with a
physical VMO. GPT `uos` / `aibox` is copied to the DTB
`load` FIT address; kernel / ramdisk / DTB go to the sibling `load`
addresses. PC = kernel. Host `vmlog` maps the last 1 MiB of the first
guest DRAM bank and writes bootlog to `/data/vm_uos.log` /
`/data/vm_aibox.log` (rotated `.1`…`.5`, 2 MiB `.older`).

`rbk kick uos` talks to `/bootstrap/rooibok-vmm` (bootfs) on
`fuchsia.virtualization.GuestManager.uos`. That starts `#vmm-uos` and
loads GPT `uos`. AIBox is `#vmm-aibox` on `.aibox`.

`rbk kick uos` therefore:

1. Identity-maps reserved DRAM at GPA `0x20000000`.
2. Overlays virt GIC on `0xfe600000` / `0xfe680000`, PL011 at
   `0xffff32000`, virtio-mmio console at `0xffff33000` (hvc0 TTY,
   SPI 0), and virtio-mmio vsock at `0xffff34000` (SPI 1). printk is
   `console=vmlog0`; `rbk vcon` is the hvc0 TTY. UOS identity-maps SoC
   PCIe plus PHY/GPIO; host vmem binds PCIe/GPIO SPIs (INTID 281+).
   Host MMU-600 (`0xfc900000`) attaches listed SIDs as S2_TRANS.
   AIBOX
   identity-maps NPU. UOS CID is 3, AIBOX CID is 4.
   Guest-to-guest vsock is spliced by `fuchsia.rooibok.ivc.Hub` in
   `rooibok_vmm` (host CID 2).
3. Reads GPT `uos` from fshost `/block/uos` into `0x24000000`.
4. Unpacks the FIT: kernel `0x21000000`, ramdisk `0x20000000`, DTB
   `0x23800000` (guest DTS already has GIC/UART/virtio-mmio/bootargs).
5. Jumps to Linux (`x0` = DTB PA). AIBox FIT load is `0x90000000`
   (1.5 GiB GPT slot); ramdisk unpack is `0x40000000` (1.25 GiB, after
   the vmlog aperture).

Early printk uses PL011. Runtime printk uses the vmlog ring
(`/data/vm_uos.log`). Interactive shell is virtio-mmio `hvc0`
(`rbk vcon`); printk does not go there:

```
rbk vcon uos
rbk vcon aibox
```

Ctrl+D detaches from the session (does not stop the guest). Ctrl+C is
delivered to the guest (e.g. interrupt `llama`), not to `rbk`.

`rbk jolt` force-halts a running guest and kicks it again:

```
rbk jolt uos
rbk jolt aibox
```

```
make BOARD=kedge2
make flash BOARD=kedge2
```

Flash `uos.img` / `aibox.img` into the GPT slots. The
guest package is cmdline only (`rooibok.guest=uos|aibox`); no packaged
kernel. Linux takes memory, cpus, cmdline, and pin from the guest DTB
in the FIT.

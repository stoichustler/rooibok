# Rooibok Hyper Drivers

Host-side helpers for UOS and AIBox guests.

- `bootloader.cc` — load GPT `rooibok-uos` / `rooibok-aibox` (FIT) into
  guest DRAM, unpack kernel / ramdisk / DTB, jump to Linux.
- `vmlog.cc` — host consumer of the ring in the last 1 MiB of the guest
  DRAM aperture. Linux can write the ring; the old guest-LK producer is gone.
  Lines go to syslog and `/data/vm_uos.log` / `/data/vm_aibox.log`.

Host DTB `reserved-memory` holds UOS (`0x10000000`) and AIBox
(`0x18000000` plus `0x100000000`, skipping RK3588 MMIO) out of the host
PMM. `Guest::InitResvGuestDram` identity-maps each bank (GPA = HPA) with a
physical VMO. GPT `rooibok-uos` / `rooibok-aibox` is copied to the DTB
`load` FIT address; kernel / ramdisk / DTB go to the sibling `load`
addresses. PC = kernel. Host `vmlog` maps the last 1 MiB of the first
guest DRAM bank and writes bootlog to `/data/vm_uos.log` /
`/data/vm_aibox.log` (rotated `.1`…`.5`, 2 MiB `.older`).

`rbk kick uos` talks to `/bootstrap/rooibok-vmm` (bootfs) on
`fuchsia.virtualization.GuestManager.uos`. That starts `#vmm-uos` and
loads GPT `rooibok-uos`. AIBox is `#vmm-aibox` on `.aibox`.

`rbk kick uos` therefore:

1. Identity-maps reserved DRAM at GPA `0x10000000`.
2. Overlays virt GIC on `0xfe600000` / `0xfe680000`, PL011 at
   `0xffff32000`, and virtio-mmio console at `0xffff33000` (hvc0 TTY,
   SPI 0). printk is `console=vmlog0`; `rbk vcon` is the hvc0 TTY.
   UOS identity-maps SoC PCIe for WiFi; AIBOX identity-maps NPU.
3. Reads GPT `rooibok-uos` from fshost `/block/rooibok-uos` into `0x14000000`.
4. Unpacks the FIT: kernel `0x11000000`, ramdisk `0x13800000`, DTB
   `0x10800000` (guest DTS already has GIC/UART/virtio-mmio/bootargs).
5. Jumps to Linux (`x0` = DTB PA).

Early printk uses PL011. Runtime printk uses the vmlog ring
(`/data/vm_uos.log`). Interactive shell is virtio-mmio `hvc0`
(`rbk vcon`); printk does not go there:

```
rbk vcon uos
rbk vcon aibox
```

```
make BOARD=kedge2
make flash BOARD=kedge2
```

Flash `rooibok-uos.img` / `rooibok-aibox.img` into the GPT slots. The
guest package is cmdline only (`rooibok.guest=uos|aibox`); no packaged
kernel. Linux takes memory, cpus, cmdline, and pin from the guest DTB
in the FIT.

# Rooibok — Khadas Edge 2 (RK3588S)

8 GiB DRAM, 32 GiB eMMC, 8 cores (4×A55 + 4×A76).

| region | range | size | pCPU | LK |
|---|---|---|---|---|
| Rooibok host | `0x00000000..0x20000000` | 512 MiB (`kernel.memory-limit-mb=512`) | 0–1 | `rk3588-lkboot` |
| UOS VM | `0x20000000..0x28000000` | 128 MiB | 0, 1 | VMM FIT bootloader |
| AIBox-OS VM | `0x28000000..0x200000000` | 7.375 GiB | 2–7 | VMM FIT bootloader |

VMM load (inside that window):

| | kernel | ramdisk | DTB | FIT |
|---|---|---|---|---|
| UOS | `0x21000000` (40 MiB) | `0x23800000` (8 MiB) | `0x20800000` | `0x24000000` (64 MiB) |
| AIBox-OS | `0x2a000000` | `0x38000000` | `0x28800000` | `0x90000000` |

```
make BOARD=kedge2
make flash BOARD=kedge2
```

`make BOARD=kedge2` builds the host FIT and `lk.img`. Host LK loads GPT `rooibok`; VMM
loads `rooibok-uos` / `rooibok-aibox` and jumps to Linux. UART2 1.5 Mbps:
`picocom -b 1500000 /dev/ttyUSB0`.

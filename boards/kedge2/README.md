# Rooibok — Khadas Edge 2 (RK3588S)

8 GiB DRAM, 32 GiB eMMC, 8 cores (4×A55 + 4×A76).

| region | range | size | pCPU | LK |
|---|---|---|---|---|
| Rooibok host | `0x00000000..0x10000000` | 256 MiB | 0–1 | `rk3588-lkboot` |
| UOS VM | `0x10000000..0x18000000` | 128 MiB | 0, 1 | `rk3588-vboot-uos` |
| AIBox-OS VM | `0x18000000..0x200000000` | 7.625 GiB | 2–7 | `rk3588-vboot-aibox` |

Guest vboot load (inside that window):

| | LK | kernel | ramdisk | FIT |
|---|---|---|---|---|
| UOS | `0x10a00000` | `0x11000000` (40 MiB) | `0x13800000` (8 MiB) | `0x14000000` (64 MiB) |
| AIBox-OS | `0x19000000` | `0x1a000000` | `0x1e000000` | `0x20000000` |

```
make BOARD=kedge2
make lk BOARD=kedge2
make flash BOARD=kedge2
```

`make lk` builds host `lk.img` plus `lk-uos.img` / `lk-aibox.img`. Host LK
loads GPT `rooibok` (`rooibok.img`); guest LK loads `rooibok-uos` /
`rooibok-aibox`. UART2 1.5 Mbps: `picocom -b 1500000 /dev/ttyUSB0`.

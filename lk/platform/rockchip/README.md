# Rockchip (RK356x / RK3588)

BL33 at `0x00a00000`. SPL (idbloader) loads the `uboot` GPT slot (LBA
`0x4000`); `make flash` writes `lk.img` there and `rooibok.img` to `rooibok`.

| | RK3566 ZERO 3W | RK3588S Edge 2 |
|--|--|--|
| DTS | `lk/boards/zero3w/rk3566-zero3w.dts` | `lk/boards/kedge2/rk3588-kedge2.dts` |
| UART2 | DW8250 `0xfe660000` SPI 118 | DW8250 `0xfeb50000` SPI 333 |
| baud | 1.5 Mbps, left as SPL programmed it | same |
| GIC | v3 GICD `0xfd400000` GICR `0xfd460000` | v3 GICD `0xfe600000` GICR `0xfe680000` |
| eMMC | SDHCI `0xfe310000` | SDHCI `0xfe2e0000` |
| kernel load | `0x04000000` (from GPT `rooibok`) | `0x04000000` (host 256 MiB window) |
| ramdisk | `0x0a200000` (ZBI in FIT) | `0x04800000` (inside 256 MiB) |

kedge2 DRAM split (see `lk/boards/kedge2/rk3588-kedge2.dts`):

| | range | size | pCPU | boot |
|--|--|--|--|--|
| Rooibok host | `0x00000000..0x10000000` | 256 MiB | 0–1 shared | `rk3588-lkboot` |
| UOS | `0x10000000..0x18000000` | 128 MiB | 0, 1 | VMM FIT bootloader |
| AIBox-OS | `0x18000000..0x200000000` | 7.625 GiB | 2–7 | VMM FIT bootloader |

Numbers from u-boot-zero3w / u-boot-kedge2 DTS and `rk3568_common.h` / `rk3588_common.h`.

Host LK loads GPT `rooibok` (`rooibok.img`). The VMM loads GPT
`rooibok-uos` / `rooibok-aibox` and jumps to Linux.

```sh
make BOARD=zero3w
make BOARD=kedge2
make flash BOARD=zero3w
make flash BOARD=kedge2
```

SPL looks for FDT magic (`d00dfeed`) at GPT `uboot` LBA `0x4000`. Flash `lk.img` (ATF firmware + LK loadable), not raw `lk.bin`.

Host tools on PATH: `mkimage` (`apt install u-boot-tools`), `rkdeveloptool`.

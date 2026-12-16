# Rockchip (RK356x / RK3588)

BL33 at `0x00a00000`. SPL (idbloader) loads the `uboot` GPT slot (LBA
`0x4000`); `make flash` writes `lk.img` there and the HEE combo to `kernel`.

| | RK3566 ZERO 3W | RK3588S Edge 2 |
|--|--|--|
| DTS | `lk/boards/zero3w/rk3566-zero3w.dts` | `lk/boards/kedge2/rk3588-kedge2.dts` |
| UART2 | DW8250 `0xfe660000` SPI 118 | DW8250 `0xfeb50000` SPI 333 |
| baud | 1.5 Mbps, left as SPL programmed it | same |
| GIC | v3 GICD `0xfd400000` GICR `0xfd460000` | v3 GICD `0xfe600000` GICR `0xfe680000` |
| eMMC | SDHCI `0xfe310000` | SDHCI `0xfe2e0000` |
| kernel load | `0x04000000` (combo, 128 MiB GPT) | same |
| ramdisk | optional `0x0a200000` | same |

Numbers from u-boot-zero3w / u-boot-kedge2 DTS and `rk3568_common.h` / `rk3588_common.h`.

Payload type is from magic (ARM64 Linux Image / ZBI), not a hardcoded filename. GPT names can be overridden:

```sh
make lk BOARD=zero3w LKBOOT_KERNEL_PART=boot LKBOOT_RAMDISK_PART=initrd
make lk BOARD=zero3w
make lk BOARD=kedge2
make flash BOARD=zero3w
make flash BOARD=kedge2
```

SPL looks for FDT magic (`d00dfeed`) at GPT `uboot` LBA `0x4000`. Flash `lk.img` (ATF firmware + LK loadable), not raw `lk.bin`.

Host tools on PATH: `mkimage` (`apt install u-boot-tools`), `rkdeveloptool`.

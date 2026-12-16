# Rockchip flash (rkdeveloptool)

Host tool: `rkdeveloptool` (`apt install rkdeveloptool`).

```
make lk BOARD=zero3w
make flash BOARD=zero3w
make lk BOARD=kedge2
make flash BOARD=kedge2
```

## Images to boot

| Slot | File | What |
| --- | --- | --- |
| Maskrom `db` | `lk/boards/zero3w/rk356x_spl_loader.bin` or `lk/boards/kedge2/rk3588_spl_loader.bin` | SPL + DDR. Not a GPT partition. |
| GPT `uboot` LBA `0x4000` | `out/<board>/lk/lk.img` | TFA BL31 + LK BL33 FIT. SPL loads this. |
| GPT `kernel` LBA `0x8000` | `linux-arm64-boot-shim.bin` (or a combo) | ARM64 Image. LK jumps here. |

Ramdisk and FVM are optional. GPT names live in `*-parameter.txt` next to the loader.

```
make flash BOARD=zero3w FLASH_RESET=1
```

| Env | Default | Meaning |
| --- | --- | --- |
| `FLASH_GPT` | 1 | rewrite GPT |
| `FLASH_LK` | 1 | write `lk.img` to `uboot` |
| `FLASH_KERNEL` | 1 | write kernel image (skipped if missing) |
| `FLASH_RAMDISK` | 0 | unused; no ramdisk GPT slot |
| `FLASH_FVM` | 0 | write FVM if present |
| `FLASH_RESET` | 0 | `rd` after flash |
| `FLASH_SUDO` | 1 | re-exec as root |
| `KERNEL` | `out/$(BOARD)/…/linux-arm64-boot-shim.bin` | kernel path |
| `TOOL` | PATH | `rkdeveloptool` binary |

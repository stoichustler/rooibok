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
| GPT `uboot` LBA `0x4000` | `out/<board>/lk/lk.img` | TFA BL31 + host LK BL33 FIT. SPL loads this. |
| GPT `rooibok` LBA `0x8000` | `out/<board>/rooibok.img` | Host FIT (boot-shim + fuchsia.zbi). Host LK loads this. |
| GPT `lk-uos` / `rooibok-uos` | `lk-uos.img` / `rooibok-uos.img` | UOS guest LK, then UOS FIT. |
| GPT `lk-aibox` / `rooibok-aibox` | `lk-aibox.img` / `rooibok-aibox.img` | AIBox-OS guest LK, then AIBox FIT. |

Ramdisk and FVM are optional. GPT names live in `*-parameter.txt` next to the loader.

```
make flash BOARD=zero3w FLASH_RESET=1
```

| Env | Default | Meaning |
| --- | --- | --- |
| `FLASH_GPT` | 1 | rewrite GPT |
| `FLASH_LK` | 1 | write `lk.img` to `uboot` |
| `FLASH_ROOIBOK` | 1 | write `rooibok.img` (skipped if missing) |
| `FLASH_RAMDISK` | 0 | unused; no ramdisk GPT slot |
| `FLASH_FVM` | 0 | write FVM if present |
| `FLASH_RESET` | 0 | `rd` after flash |
| `FLASH_SUDO` | 1 | re-exec as root |
| `ROOIBOK` | `out/$(BOARD)/rooibok.img` | host FIT path |
| `TOOL` | PATH | `rkdeveloptool` binary |

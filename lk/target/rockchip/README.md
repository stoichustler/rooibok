# Rockchip target

`PLATFORM := rockchip`. SoC is selected by the project:

- `project/rk3566-lkboot.mk` — RK3566 / Radxa ZERO 3W (`lk/boards/zero3w/rk3566-zero3w.dts`)
- `project/rk3588-lkboot.mk` — RK3588S / Khadas Edge 2 host (`lk/boards/kedge2/rk3588-kedge2.dts`)
- `project/rk3588-vboot-uos.mk` — UOS guest vboot (128 MiB at `0x10000000`)
- `project/rk3588-vboot-aibox.mk` — AIBox-OS guest vboot (7.625 GiB at `0x18000000`)

See `platform/rockchip/README.md`.

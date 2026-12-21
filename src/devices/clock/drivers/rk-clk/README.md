# rk-clk

RK3588 CRU (`clock-controller@fd7c0000`, `0xfd7c0000` / `0x5c000`) as
`fuchsia.hardware.clockimpl`.

eMMC clocks match u-boot-kedge2 `rk3588s.dtsi` `sdhci@fe2e0000`:

| id | name | source |
|----|------|--------|
| 312 | hclk_emmc | gate CLKGATE_CON(31) bit 4, parents HCLK_NVM / HCLK_NVM_ROOT |
| 313 | aclk_emmc | gate bit 5, parent ACLK_NVM_ROOT |
| 314 | cclk_emmc | CLKSEL_CON77 mux/div; `rk-sdmmc` sets ident 375 kHz |
| 315 | bclk_emmc | CLKSEL_CON78 mux/div, assigned 200 MHz |
| 316 | tmclk_emmc | xin24m, assigned 24 MHz |

Hiword CRU writes are `rk_clrsetreg`. Gates are `CLK_GATE_SET_TO_DISABLE`.

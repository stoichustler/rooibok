# kedge2 board driver

Publishes RK3588 CRU (`rk-clk` at `0xfd7c0000`) with eMMC clock-init
metadata, then the eMMC (`sdhci@fe2e0000`, dwcmshc) as a composite of
that pdev, `clock-init`, and `cclk_emmc` (id 314). `rk-sdmmc` binds
after clocks are applied and sets CCLK via CRU (dwcmshc ignores the
SDHCI divider). `meta/kedge2-partition-map.json` is loaded at runtime
and offered as `fuchsia.boot.metadata.PartitionMap` (`uboot`, `misc`,
`rooibok`, `rooibok-uos`, `rooibok-aibox`, `fvm`).
fshost publishes the guest GPT slots at `/block/rooibok-uos` and
`/block/rooibok-aibox`.

# Rooibok

Fuchsia OS F29.1 port.

To compile rooibok, rooibok-sdk is needed.

```text
rooibok-sdk
├── prebuilt
├── README.md
├── sdk-manifest.json
└── third_party
```

- [x] QEMU ARM64
- [ ] Radax Zero 3W

- [x] llama2.c port on rooibok

## Architecture

- [x] Khadas Edge2 (8G RAM, 32G eMMC)

```text
                      SPL + DDR
                          │
                          ▼
            GPT uboot: TFA BL31 + LK BL33
                          │
                          ▼
        GPT rooibok: boot-shim + fuchsia.zbi
                          │
                          ▼
  ┌───────────────────────┴────────────────────────────┐
  │ Rooibok host — Zircon                              │
  │ 512 MiB, pCPU 0–7                                  │
  │                                                    │
  │ dash    llama/llmd (TinyStories)                   │
  │                                                    │
  │                 guest_manager                      │
  │               ┌───────┴───────┐                    │
  │               │               │                    │
  │            vmm-uos        vmm-aibox                │
  └───────────────┬───────────────┬────────────────────┘
                  │               │
                  ▼               ▼
  ┌───────────────┴────┐   ┌──────┴────────────────────┐
  │ UOS — Linux        │   │ AIbox — Linux             │
  │ 256 MiB            │   │ ~7 GiB                    │
  │ 2 vCPU / 0–1       │   │ 6 vCPU / 2–7              │
  │ GPT uos.img        │   │ GPT aibox.img 1.5 GiB     │
  │                    │   │                           │
  │ PCIe Wi-Fi         │   │ llama-server              │
  │ aimini             │   │   Qwen3                   │
  │ rbk-ivc :8080      │   │ rbk-ivc                   │
  └────────┬───────────┘   └────────────▲──────────────┘
           │                            │
           └──── vsock CID 4:8080 ──────┘
```

Refer to [rooibok.md](src/rooibok/notes/rooibok.md) for the note index and reading order.


---

- [x] [coai](coai/README.md) - re-implemented VIM

---

EVERYDAY'S A HUSTLE.
# Rooibok

Hub for `src/rooibok/` notes. Repo [README](../../../README.md) is the product picture
(host + UOS + AIbox). This file is where to look next.

---

- [ ] VMM supports
  - [x] virtio-mmio
  - [x] virtio-console
  - [x] virtio-vsock
  - [x] rbk info/kick/halt/jolt [VM]
  - [x] passthrough

- [x] AIbox supports
  - [x] [llama2.c](https://github.com/karpathy/llama2.c.git) porting
  - [x] [llm.c](https://github.com/karpathy/llm.c.git) porting
  - [x] aimini tiny embedded AI agent

---

## Where to look

Read in this order. Each file's "Next" points at the following one.

| # | File | What it is | Then open |
|---|------|------------|-----------|
| 1 | [../../../README.md](../../../README.md) | Boot chain, host vs UOS vs AIbox | this file |
| 2 | this file | Status + index | [../README.md](../README.md) |
| 3 | [../README.md](../README.md) | Userspace virt tree, `kstats -v` | [rust.md](rust.md) |
| 4 | [rust.md](rust.md) | Rust vs C++, FIDL, vDSO vs libc | [../bin/guest/README.md](../bin/guest/README.md) |
| 5 | [../bin/guest/README.md](../bin/guest/README.md) | CLI (`rbk`) → GuestManager FIDL | [../bin/rbk/README.md](../bin/rbk/README.md) |
| 6 | [../bin/rbk/README.md](../bin/rbk/README.md) | In-VMM Rooibok extras (mmio, IVC) | [../bin/aibox/README.md](../bin/aibox/README.md) |
| 7 | [../bin/aibox/README.md](../bin/aibox/README.md) | Host `llama` / `llmd` | aibox `meta/` chain below |

Code that has no dedicated note (open after `rust.md` if that is the topic):

| Want | Path |
|------|------|
| Production manager + two VMs | `bin/guest_manager/` (`meta/rooibok_vmm.cml`) |
| VMM, guest, vCPU | `bin/vmm/` |
| Out-of-process virtio | `bin/vmm/device/virtio_*` |
| Hypervisor syscalls | `zircon/vdso/guest.fidl`, `zircon/kernel/hypervisor/` |

Side paths (not on the main chain):

- Guest firmware blobs: [arm64 dts](../bin/vmm/arch/arm64/dts/README.md)
- vsock: [virtio_vsock](../bin/vmm/device/virtio_vsock/)

AIbox learning notes (from [aibox README](../bin/aibox/README.md)):

1. [ML.md](../bin/aibox/meta/ML.md) — classical ML
2. [LLM.md](../bin/aibox/meta/LLM.md) — LLM basics
3. [llama2.md](../bin/aibox/meta/llama2.md) — how host `llama` runs
4. [llmd.md](../bin/aibox/meta/llmd.md) — how host `llmd` trains
5. [llama.md](../bin/aibox/meta/llama.md) — llama.cpp checkbox
6. [roadmap.md](../bin/aibox/meta/roadmap.md) — LLM engineer map

---

Next: [../README.md](../README.md)

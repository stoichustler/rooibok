# Local Qwen 4 for coai

How this host runs Qwen4 through llama.cpp, and how coai (`Space` `k`) talks to it.

No config file. llama-server is the model. coai is the client.

## What we set up

| Piece | Where |
|---|---|
| GPU | NVIDIA GeForce RTX 5060 Laptop GPU, 8 GB, compute 12.0 (Blackwell) |
| CUDA | 12.8 at `/usr/local/cuda-12.8` (driver 580, CUDA 13.0 capable) |
| llama.cpp source | `[DIR]/llama.cpp` |
| llama.cpp install | `~/.local/opt/llama.cpp/bin/`, linked from `~/.local/bin/` |
| Weights | `[DIR]/Qwen4-GGUF/` (already downloaded) |
| Server | `llama-server` on `127.0.0.1:9931`, model id `qwen4` |
| coai client | `coai/src/agent/qwen.cc` → `http://127.0.0.1:9931/v1` |

The 5060 cannot hold a 35B MoE. Experts stay in RAM (`-cmoe`). Attention and a hot-expert cache go on the GPU (`--moe-cache-fit`).

## 1. Build llama.cpp (CUDA)

Host needs: CMake, Ninja, gcc 13, CUDA 12.8 (`nvcc` at `/usr/local/cuda-12.8/bin/nvcc`).

```sh
export PATH="/usr/local/cuda-12.8/bin:$PATH"
cd [DIR]/llama.cpp
rm -rf build
cmake -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DGGML_CUDA=ON \
  -DGGML_CUDA_NCCL=OFF \
  -DCMAKE_CUDA_COMPILER=/usr/local/cuda-12.8/bin/nvcc \
  -DCUDAToolkit_ROOT=/usr/local/cuda-12.8 \
  -DCMAKE_CUDA_ARCHITECTURES=120a-real \
  -DCMAKE_INSTALL_RPATH="/usr/local/cuda-12.8/lib64;\$ORIGIN" \
  -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON
cmake --build build --config Release -j 16
```

`120a-real` is this GPU only (Blackwell sm_120). NCCL is off: one GPU, library not installed.

Check:

```sh
./build/bin/llama-cli --list-devices
# CUDA0: NVIDIA GeForce RTX 5060 Laptop GPU
```

Rebuild later without wiping `build/`:

```sh
export PATH="/usr/local/cuda-12.8/bin:$PATH"
cmake --build [DIR]/llama.cpp/build --config Release -j 16
```

## 2. Install on this host

`cmake --install` to `/usr/local` needs sudo and splits `bin/` from `.so` files, which breaks `$ORIGIN` rpath. Copy the build tree instead:

```sh
SRC=[DIR]/llama.cpp/build/bin
DEST=$HOME/.local/opt/llama.cpp/bin
mkdir -p "$DEST"
cp -a "$SRC"/lib*.so* "$SRC"/llama "$SRC"/llama-* "$DEST/"
ln -sfn "$DEST"/llama-cli      "$HOME/.local/bin/llama-cli"
ln -sfn "$DEST"/llama-server   "$HOME/.local/bin/llama-server"
ln -sfn "$DEST"/llama-bench    "$HOME/.local/bin/llama-bench"
ln -sfn "$DEST"/llama-quantize "$HOME/.local/bin/llama-quantize"
```

`~/.local/bin` is already on PATH. Open a new shell if `which llama-server` is empty.

## 3. Weights

Local, two shards + optional vision projector:

```text
[DIR]/Qwen4-GGUF/UD-IQ3_XXS/Qwen4-35B-A3B-UD-IQ3_XXS-00001-of-00002.gguf   (~17G)
[DIR]/Qwen4-GGUF/UD-IQ3_XXS/Qwen4-35B-A3B-UD-IQ3_XXS-00002-of-00002.gguf   (~11G)
[DIR]/Qwen4-GGUF/mmproj-BF16.gguf                                          (~861M, skip for text)
```

Qwen4-35B-A3B, IQ3_XXS, ~28 GB on disk. Needs ~45 GB RAM free to mmap. This machine has 62 GB.

## 4. Start llama-server

```sh
llama-server \
  -m $HOME/dispatch_GRT/Qwen4-GGUF/UD-IQ3_XXS/Qwen4-35B-A3B-UD-IQ3_XXS-00001-of-00002.gguf \
  --shard $HOME/dispatch_GRT/Qwen4-GGUF/UD-IQ3_XXS/Qwen4-35B-A3B-UD-IQ3_XXS-00002-of-00002.gguf \
  --no-mmproj \
  -cmoe \
  --moe-cache-fit \
  -ngl 99 \
  -c 8192 \
  --host 127.0.0.1 \
  --port 9931 \
  --alias qwen4
```

| Flag | Why |
|---|---|
| `-m` + `--shard` | both GGUF parts |
| `--no-mmproj` | skip vision; 8 GB VRAM is already tight |
| `-cmoe` | MoE experts in RAM |
| `--moe-cache-fit` | hot experts in leftover VRAM |
| `-ngl 99` | non-expert layers on the 5060 |
| `-c 8192` | context; drop to `4096` on CUDA OOM |
| `--host 127.0.0.1` | localhost only |
| `--alias qwen4` | API model name coai uses |

Leave that terminal running. Ctrl-C stops it. First load mmaps ~28 GB; wait until the log shows the listener.

Health:

```sh
curl http://127.0.0.1:9931/health
# {"status":"ok"}

curl http://127.0.0.1:9931/v1/models
```

This llama.cpp build has no embedded web UI (`GET /` is 404). Use the OpenAI-compatible API.

Smoke test:

```sh
curl http://127.0.0.1:9931/v1/chat/completions \
  -H 'Content-Type: application/json' \
  -d '{
    "model": "qwen4",
    "messages": [{"role": "user", "content": "Hello"}],
    "max_tokens": 64
  }'
```

## 5. Wire coai

Default agent is Qwen, not Grok.

| File | Role |
|---|---|
| `src/include/agent/` | agent headers |
| `src/agent/backend.cc` | POST `/v1/chat/completions` (Qwen or Grok) |
| `src/agent/tools.cc` | read / write / str_replace / list / mkdir / grep / shell / wait / todo / buffer |
| `src/agent/agent.cc` | Qwen unless `COAI_BACKEND=grok`; tool loop |

Defaults in `qwen.cc`:

- base `http://127.0.0.1:9931/v1`
- model `qwen4`
- no API key
- `enable_thinking: false` (short replies on 8 GB)

Rebuild coai after pulling:

```sh
cd /media/beau/neutrino/flowstate/rooibok/coai
make
```

Use it (needs a tty, llama-server already up):

```sh
./coai FILE
```

`Space` `k` → type → Enter. `Esc` closes the panel.

### Env

| Variable | Default | Meaning |
|---|---|---|
| `COAI_BASE_URL` | `http://127.0.0.1:9931/v1` | OpenAI-style base |
| `COAI_MODEL` | `qwen4` | must match `--alias` |
| `COAI_API_KEY` | empty | llama-server does not need one |
| `COAI_BACKEND` | (unset = qwen) | `grok` to use xAI |

Grok:

```sh
COAI_BACKEND=grok XAI_API_KEY=... ./coai FILE
```

## 6. If it fails

| Symptom | Fix |
|---|---|
| `llama-cli: command not found` | new shell, or `export PATH="$HOME/.local/bin:$PATH"` |
| `nvcc` / CUDA compiler not found | `export PATH="/usr/local/cuda-12.8/bin:$PATH"` and wipe `build/` |
| CUDA OOM | `-c 4096`, keep `--moe-cache-fit` |
| RAM swap / very slow | close other apps; 35B mmap needs tens of GB |
| missing tensors | both shards: first in `-m`, second in `--shard` |
| coai curl error / empty reply | llama-server not running, or `--alias` ≠ `COAI_MODEL` |
| `GET /` 404 | expected; there is no web UI on this build |

Vision (optional, eats VRAM): drop `--no-mmproj` and add `--mmproj [DIR]/Qwen4-GGUF/mmproj-BF16.gguf`. Prefer `--no-mmproj-offload` on 8 GB.

## 7. Everyday

1. Start llama-server (section 4).
2. `cd [DIR]/rooibok/coai && ./coai FILE`
3. `Space` `k`
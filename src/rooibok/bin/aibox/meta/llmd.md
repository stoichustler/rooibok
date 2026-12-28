# How `llmd` works (tiny GPT trainer)

Prev: [llama2.md](llama2.md). Next: [llama.md](llama.md). Hub: [../../../notes/rooibok.md](../../../notes/rooibok.md).

Host educational demo. Port of [llm.c](https://github.com/karpathy/llm.c)
`train_gpt2.c` (MIT). CPU fp32, no CUDA, no OpenMP.

This is **not** `llama` (inference, Llama/SwiGLU/RoPE) and **not** GPT-2 124M.

Files:

| file | job |
|------|-----|
| `src/training/llmd.cc` | flags, train loop, print loss, sample |
| `src/training/train.cc` | encoder, attn, GELU MLP, CE, AdamW |
| `src/training/llmd.h` | shapes, GPT structs |
| `src/training/dataloader.h` | one token file → (inputs, targets) |
| `src/tokenizer.cc` | decode sample pieces (tok512 BPE) |
| `meta/llmd_tokens.bin` | 512 tok512 ids (bootfs `/boot/aibox/`) |
| `meta/tok512.model` | same tokenizer as `llama` |

Default: **V=512, C=64, L=2, heads=8, B=1, T=32**, 20 steps, lr `1e-3`.

## 1. Command

```
  llmd
       |
       v
  main()  loads  /boot/aibox/llmd_tokens.bin
          loads  /boot/aibox/tok512.model
          gpt_init()  random Gaussian weights
       |
       v
  for step in 1..N:
      next batch → gpt_forward → gpt_backward → gpt_update
      print loss on stderr
       |
       v
  greedy sample a few tokens (BOS=1)
```

```
llmd
llmd -n 8
llmd -n 20 -t 16 -s 1337
```

## 2. One train step

```
  tokens.bin
       |
       v
  TokenLoader   ids[0 .. B*T]     inputs
                ids[1 .. B*T+1]   targets   (next token)
       |
       v
  gpt_forward   residual stream (B,T,C)
       |
       v
  mean cross-entropy   ←  -log softmax(logits)[target]
       |
       v
  gpt_backward  dL/dθ through the same graph
       |
       v
  gpt_update    AdamW  θ -= lr * (m̂ / (√v̂ + ε))
```

`ML.md`: softmax + CE (§2.2, §9), backprop (§9.3), Adam (§9.4).

## 3. One layer (GPT-2 block, not Llama)

```
                    x (B, T, C)
                     |
            +--------+--------+
            |                 |
            v                 |
         LayerNorm            |
            |                 |
        QKV matmul            |
            |                 |
     causal attention         |
            |                 |
           proj               |
            |                 |
            +----> add ------> x
                     |
            +--------+--------+
            |                 |
            v                 |
         LayerNorm            |
            |                 |
        FC → GELU → proj      |
            |                 |
            +----> add ------> x
```

Then final LN, `logits = x @ Wte.T` (tied embeddings), softmax over V=512.

Llama (`llama2.md`) uses RMSNorm, RoPE, SwiGLU, GQA, int8. This trainer does not.

## 4. RAM on the 512 MiB host

Train workspace is **weights + grads + Adam m/v + activations + act-grads**:

```
bytes ≈ (4 * P + 2 * A) * 4
```

| config | workspace |
|--------|-----------|
| **this demo** L=2 C=64 V=512 B=1 T=32 | **~3.2 MiB** |
| L=5 (llama-shaped), same rest | ~6.7 MiB |
| GPT-2 124M, even B=1 T=32 | **~2.0 GiB** (weights alone ~498 MiB) |

`gpt_init` refuses if that total exceeds 64 MiB (`LLMD_MAX_TRAIN_BYTES`).
The host cap is 512 MiB (`kernel.memory-limit-mb=512`); do not try 124M.

`llmd` prints `num_parameters`, `num_activations`, and workspace bytes at start.

## 5. Data file

`llmd_tokens.bin` is llm.c gpt-2 layout:

```
  header[256] int32    magic 20240520, version 1, ntok = header[2]
  then ntok uint16     tok512 ids
```

512 tokens, a handful of TinyStories-style sentences encoded with `tok512.model`.
Repeated to fill the file. Enough for B*T+1 = 33.

## 6. Where to read in the code

1. `main` in `llmd.cc` — flags, loop, sample
2. `tokenloader_next` in `dataloader.h` — shift-by-one targets
3. `gpt_forward` / `gpt_backward` / `gpt_update` in `train.cc`
4. `gpt_init` — size check, Gaussian init

---

EVERYDAY'S A HUSTLE.

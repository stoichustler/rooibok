# How `llama` works (TinyStories 260K, int8)

Prev: [LLM.md](LLM.md). Next: [llmd.md](llmd.md). Hub: [../../../notes/rooibok.md](../../../notes/rooibok.md).

This is **not** a chatbot. It predicts the next token of a children's story,
over and over, until `-n` steps are done.

Files:

| file | job |
|------|-----|
| `llama.cc` | load weights, one transformer step, sample, generate loop |
| `tokenizer.cc` | text ↔ token ids (BPE) |
| `../meta/stories260K.q80.bin` | int8 weights (bootfs `/boot/aibox/`) |
| `../meta/tok512.model` | 512-piece vocab |

This model: **dim=64, 5 layers, 8 heads, 4 KV heads, vocab=512, seq=512**.

## 1. Command to tokens

```
  llama "hi"
       |
       v
  main()  loads  /boot/aibox/stories260K.q80.bin
          loads  /boot/aibox/tok512.model
       |
       v
  encode("hi")  ->  token ids   e.g.  [1,  ?,  ?]
                    ^ BOS=1
       |
       v
  generate()  feeds one id at a time into forward()
```

`encode` (in `tokenizer.cc`) is greedy BPE:

```
  "hi"
    -> UTF-8 bytes
    -> longest vocab pieces  (merge pairs by score)
    -> list of ints in 0..511
```

`decode` is the reverse: id → string piece, then `printf`.

## 2. One generate step

```
  token  --------->  forward()  --------->  logits[512]
  (an int)           one transformer         score per vocab id
                           |
                           v
                    if still in the prompt:  next = prompt[pos+1]
                    else:                    next = sample(logits)
                           |
                           v
                    decode(next) -> print piece
                    token = next;  pos++
```

The prompt is **forced** through the net first (so the KV cache sees "hi").
After that, each new token is sampled from logits.

```
  pos:   0        1        2        3        4     ...
        BOS  ->  "h"  ->  "i"  ->  ???  ->  ???
        \_______ prompt _______/    \___ sampled ___/
```

## 3. `forward()` — one token through 5 layers

`x` is a vector of length **dim=64**. Start by copying row `token` from the
embedding table.

```
  x  =  embedding[token]          // 64 floats

  for layer in 0..4:
      xb = rmsnorm(x)             // attention pre-norm
      Q,K,V = xb @ Wq, Wk, Wv     // int8 matmuls
      RoPE(Q, K, pos)             // rotate by position
      cache[layer, pos] = K, V
      attn = softmax(Q · K[:pos] / sqrt(head))
      xb  = attn · V[:pos]
      x  += xb @ Wo               // residual

      xb = rmsnorm(x)             // FFN pre-norm
      h1 = xb @ W1
      h3 = xb @ W3
      h  = silu(h1) * h3          // SwiGLU
      x += h @ W2                 // residual

  x = rmsnorm(x)
  logits = x @ Wcls               // 512 scores
```

Picture of **one layer** (residual stream `x` goes around both blocks):

```
                    x (64)
                     |
            +--------+--------+
            |                 |
            v                 |
       RMSNorm                |
            |                 |
        Q K V + RoPE          |
            |                 |
        attention             |
            |                 |
           Wo                 |
            |                 |
            +----> add ------> x
                     |
            +--------+--------+
            |                 |
            v                 |
       RMSNorm                |
            |                 |
        W1, W3, SiLU*W3       |
            |                 |
           W2                 |
            |                 |
            +----> add ------> x
```

**Why a KV cache?** Attention at position `pos` looks at keys/values from
`0..pos`. We store K and V per layer so we do not recompute the whole prompt
every step. Memory is `layers * seq * kv_dim` floats (~5 * 512 * 32 * 4 ≈ 320K
for K plus the same for V).

**Multi-query:** 8 query heads share **4** KV heads (`n_kv_heads=4`).
`kv_mul = 8/4 = 2` query heads share one K/V head.

## 4. Int8 (Q8_0) — why `GS=4`

Weights are stored as **int8 groups**, not fp32. Each group of `GS` values
shares one float scale:

```
  float w[i]  ≈  q[i]  *  s[i / GS]

  group 0:  q0 q1 q2 q3     s0
  group 1:  q4 q5 q6 q7     s1
  ...
```

This checkpoint uses **GS=4** because `hidden_dim=172` is not a multiple of 64
(the usual llama2.c group size). `matmul` does:

```
  for each output row i:
      acc = 0
      for each group:
          acc +=  (q_x · q_w) * s_x * s_w     // int8 dot, then scale
```

Activations are quantized to int8 **just before** each matmul (`quantize`),
then the product is dequantized into a float result.

Rooibok loads the whole `.q80.bin` with `fread` into RAM (bootfs `mmap` was
unreliable here). llama2.c itself uses `mmap`.

## 5. Sampler (`-t` `-p`)

`logits[i]` = "how much the model wants token i next".

```
  -t 0     ->  argmax (always the top id)     // greedy, deterministic
  -t 1     ->  softmax(logits) then sample
  -t high  ->  flatter distribution, more random
  -p 0.9   ->  nucleus: only sample from the smallest set of ids
               whose probs sum to 0.9
```

TinyStories 260K is tiny. Greedy (`-t 0`) is the least surprising.

## 6. Libm note (Rooibok-only)

Musl `expf` on this board can hang, so `llama_expf` / `llama_silu` are a
clamped Taylor expansion. Softmax and SwiGLU use those, not `expf`.
`cosf`/`sinf`/`powf` for RoPE still go to libm.

## 7. Where to read in the code

1. `main` in `llama.cc` — flags, load, `generate`
2. `generate` — prompt force vs sample
3. `forward` — the layer diagram above
4. `matmul` / `quantize` — int8
5. `encode` / `decode` in `tokenizer.cc` — BPE

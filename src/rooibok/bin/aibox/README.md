# llama

Prev: [../rbk/README.md](../rbk/README.md). Hub: [../../notes/rooibok.md](../../notes/rooibok.md). Next: [meta/ML.md](meta/ML.md).

Host `llama` command. Port of [llama2.c](https://github.com/karpathy/llama2.c) `runq.c`
(MIT, int8 Q8_0) plus `tokenizer.py` SentencePiece export (Llama 2 Community License).

Always uses TinyStories 260K Q8_0 and tok512:

- `/boot/aibox/stories260K.q80.bin`
- `/boot/aibox/tok512.model`

```
llama Once upon a time
llama -n 16 -t 0 Once upon a time
```

Optional: `-t` `-p` `-s` `-n`. Prints generated text, then `tokens: N/M` on stderr.

# llmd

Host educational GPT trainer. Port of [llm.c](https://github.com/karpathy/llm.c)
`train_gpt2.c` (MIT, CPU fp32). Tiny net from scratch (not GPT-2 124M, not Llama).
Prints loss each step, then a greedy sample.

Always uses tok512 + a tiny token dump:

- `/boot/aibox/llmd_tokens.bin`
- `/boot/aibox/tok512.model`

```
llmd
llmd -n 8
llmd -n 20 -t 16
```

Optional: `-n` steps (default 20), `-s` seed, `-t` sample tokens.
Progress on stderr: `step N/M  loss ... (ms)`. Sample on stdout.

Default shape: L=2, C=64, V=512, B=1, T=32 (~3 MiB train workspace).
Fits the 512 MiB host. GPT-2 124M does not (`meta/llmd.md`).

# llama.cpp

Refer to [source code](src) for more.

<!-- Reference — read in this order -->

- [ML.md](meta/ML.md) → [LLM.md](meta/LLM.md) → [llama2.md](meta/llama2.md) → [llmd.md](meta/llmd.md) → [llama.md](meta/llama.md) → [roadmap.md](meta/roadmap.md)

---

EVERYDAY'S A HUSTLE.

# llama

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

# llama.cc

Refer to [source code](src) for more.

<!-- Reference -->

- [llama2.md](meta/llama2.md)
- [LLM.md](meta/LLM.md)

---

EVERYDAY'S A HUSTLE.

# LLM Basics

Prev: [ML.md](ML.md). Next: [llama2.md](llama2.md). Hub: [../../../notes/rooibok.md](../../../notes/rooibok.md).

A learning reference for how large language models work, from tokens to
agents. Concepts follow the Stanford CME 295 VIP cheatsheet (Amidi & Amidi,
Fall 2026). The last section maps those ideas onto the tiny decoder-only
model this tree actually runs (`llama2.md`).

For more depth: https://cme295.stanford.edu and https://superstudy.guide

How to read this:

| you want | start at |
|----------|----------|
| what a token / embedding is | §1 |
| how attention and GPT-style stacks work | §2 |
| prompting, temperature, MoE | §3 |
| pretrain → SFT → preference → reasoning | §4 |
| PPO / GRPO | §5 |
| KV cache, flash attention, multi-GPU | §6 |
| agents and RAG | §7 |
| judging outputs | §8 |
| diffusion LLMs (not left-to-right) | §9 |
| this repo's `llama` binary | §10 |
| GGUF vs this tree's files | §11 |
| `*.model` tokenizer | §12 |
| `llama.cc` walkthrough | §13 |
| `tokenizer.cc` walkthrough | §14 |
| picking a GGUF for a local host | §15 |

---

## 1. Foundations

### 1.1 Tokens

A **token** is the indivisible unit the model sees: a word, a subword piece,
or a character. The model never sees "words" as humans do. It sees integer
ids from a fixed **vocabulary**.

Special tokens you will keep meeting:

| token | job |
|-------|-----|
| `[UNK]` | unknown text the tokenizer could not represent |
| `[PAD]` | filler so batched sequences share one length |
| `[BOS]` / `[CLS]` | start / "whole sequence" marker |
| `[MASK]` | placeholder a model must fill (BERT, diffusion LLMs) |

A **tokenizer** `T` splits raw text into those ids:

```
  "this teddy bear is reaaaally cute"
                 │
                 ▼
        ┌────────────────┐
        │  tokenizer T   │
        └────────┬───────┘
                 │
                 ▼
  ┌──────┬────────────┬────┬───────┬──────┬───────┬─────┐
  │ this │ teddy bear │ is │ [UNK] │ cute │ [PAD] │ ... │
  └──────┴────────────┴────┴───────┴──────┴───────┴─────┘
```

Main tokenizer families:

| type | pros | cons | example |
|------|------|------|---------|
| Word | easy to read; short sequences | huge vocab; "running" ≠ "run" | `teddy` `bear` |
| Subword | reuses roots; embeddings stay intuitive | longer sequences; more complex | `ted` `##dy` `bear` |
| Character / byte | no unknown words; tiny vocab | very long sequences; hard to interpret | `t e d d y b e a r` |

**Byte-Pair Encoding (BPE)** and **Unigram** are the usual subword schemes.
This tree's `tok512.model` is greedy BPE with 512 pieces (`llama2.md` §1).

Greedy BPE, as pseudocode:

```
encode(text):
    bytes = utf8(text)
    tokens = bytes as 1-byte pieces
    while a vocab pair (a, b) can merge:
        merge the highest-score adjacent pair (a, b) into one piece
    return list of vocab ids
```

### 1.2 Embeddings

An **embedding** is a vector `x` of length `n` that stands for a token
(or a sentence). Nearby meanings sit nearby in that space.

**Cosine similarity** between two token vectors `t1` and `t2`:

```
similarity(t1, t2):
    return dot(t1, t2) / (norm(t1) * norm(t2))   # = cos(theta), in [-1, 1]
```

`theta` is the angle between them:

```
  similar              dissimilar             independent
  ─────────────────    ─────────────────      ─────────────────
       cute                 unpleasant              airplane
        ↗ small θ                 ↘ large θ              ↑ ~90°
  teddy bear              teddy bear              teddy bear
```

| relation | picture | `theta` |
|----------|---------|---------|
| similar | `cute` near `teddy bear` | small |
| dissimilar | `unpleasant` opposite `teddy bear` | large |
| independent | `airplane` orthogonal to `teddy bear` | ~90° |

Over a huge store of embeddings, exact nearest-neighbor search is too slow.
**Approximate Nearest Neighbors (ANN)** and **Locality Sensitive Hashing
(LSH)** trade a little accuracy for speed. Dense retrieval in RAG (§7.2)
is this search.

---

## 2. Transformers

### 2.1 Attention

Given a **query** `q`, attention asks: which **keys** `k` should this
query look at, and what **values** `v` come back?

```
  tokens     a        cute     teddy bear      is      reading      .
             │         │            │          │          │         │
  values    v_a     v_cute      v_teddy      v_is    v_reading     v_.
  keys      k_a     k_cute      k_teddy      k_is    k_reading     k_.
             ▲         ▲            ▲          ▲          ▲         ▲
             └─────────┴──────┬─────┴──────────┴──────────┴─────────┘
                              │  dots with every k
                     ┌────────┴────────┐
                     │  q_teddy bear   │
                     └─────────────────┘
                   mix the v's by those weights
```

In matrix form: `Q`, `K`, `V` hold all queries, keys, and values; `dk` is
the key dimension.

```
attention(Q, K, V):
    scores  = Q @ K.T / sqrt(dk)     # scale so softmax does not saturate
    weights = softmax(scores)        # each row sums to 1
    return weights @ V               # mix values
```

**Multi-Head Attention (MHA)** runs this in `h` parallel heads, each with
its own projections `WQ_i`, `WK_i`, `WV_i`, then concatenates and mixes
with `WO`:

```
  ┌────────────┐     ┌─────────┐
  │ input Q    │────►│  WQ_1   │──┐
  │ input K    │────►│  WK_1   │──┼──► head 1 ──┐
  │ input V    │────►│  WV_1   │──┘             │
  └────────────┘     └─────────┘                │
        ⋮                  ⋮                    ├──► concat ──► WO ──► output
  ┌────────────┐     ┌─────────┐                │
  │ input Q    │────►│  WQ_h   │──┐             │
  │ input K    │────►│  WK_h   │──┼──► head h ──┘
  │ input V    │────►│  WV_h   │──┘
  └────────────┘     └─────────┘
```

```
mha(x):
    heads = []
    for i in 1..h:
        Q = x @ WQ[i]
        K = x @ WK[i]
        V = x @ WV[i]
        heads.append(attention(Q, K, V))
    return concat(heads) @ WO
```

Cheaper cousins that **share** keys and values across heads:

| variant | what is shared |
|---------|----------------|
| Multi-Query Attention (MQA) | one K, one V for all query heads |
| Grouped-Query Attention (GQA) | a few KV heads, several query heads each |

This tree uses GQA: 8 query heads, 4 KV heads (`n_kv_heads=4` in
`llama2.md` §3).

### 2.2 Architecture

The **Transformer** is a stack of encoders and/or decoders built on
self-attention. Encoders turn the input into embeddings. Decoders use those
(and what they have already written) to predict the next token.

Originally built for translation; now the default for almost every
sequence job.

```
  source: "my teddy bear is cute ."          target: "mon ours en peluche"

  ┌──────────┐                               ┌──────────┐
  │ Encoder  │─┐                             │ Decoder  │──► ... ──► next token
  └──────────┘ │                             └──────────┘
       ▲       │                                  ▲
       │       │                                  │
  ┌──────────┐ │                             ┌──────────┐
  │ Encoder  │─┴────────────────────────────►│ Decoder  │
  └──────────┘                               └──────────┘
       ▲                                          ▲
  my teddy bear is cute .                   [BOS] mon ours ...
```

| block | what its embeddings mean |
|-------|--------------------------|
| **Encoder** | meaning of the input |
| **Decoder** | meaning of the input **and** the output so far |

Inside one **encoder** block:

```
                    x
                    │
         ┌──────────┼──────────┐
         │          │          │ residual
         │          ▼          │
         │   ┌────────────┐    │
         │   │   Self-    │    │
         │   │ Attention  │    │     Q, K, V all from x
         │   │  (Q K V)   │    │
         │   └─────┬──────┘    │
         │         │           │
         │         ▼           │
         │        add ◄────────┘
         │         │
         │    ┌────┴────┐
         │    │   FFN   │
         │    └────┬────┘
         │         │
         └────────►add
                   │
                   x'
```

```
encoder_block(x):
    x = x + self_attention(x)          # Q, K, V from x
    x = x + ffn(x)
    return x
```

Inside one **decoder** block, two extra constraints:

```
                    x
                    │
              ┌─────┴──────┐
              │  Masked    │  cannot look at future tokens
              │ Self-Attn  │
              └─────┬──────┘
                    │
                   add  (residual)
                    │
              ┌─────┴──────┐
              │   Cross-   │  Q from decoder
              │ Attention  │  K, V from encoder
              └─────┬──────┘
                    │
                   add  (residual)
                    │
              ┌─────┴──────┐
              │    FFN     │
              └─────┬──────┘
                    │
                   add  (residual)
```

```
decoder_block(x, encoder_out):
    x = x + masked_self_attention(x)              # future positions = -inf
    x = x + cross_attention(Q=x, K=encoder_out, V=encoder_out)
    x = x + ffn(x)
    return x
```

**Masked** self-attention zeros out future positions so the model cannot
cheat by reading the token it is supposed to predict.

**Position embeddings** tell the model *where* a token sits. They can be
fixed (sinusoid) or learned. **Rotary Position Embeddings (RoPE)** rotate
`Q` and `K` by an angle that depends on position, so relative distance
falls out of the dot product. This tree applies RoPE to Q and K every
layer (`llama2.md` §3).

```
rope(Q, K, pos):
    angle = pos * theta_base
    Q = rotate(Q, angle)
    K = rotate(K, angle)
    return Q, K
```

### 2.3 Variants

**Encoder-only — BERT** (*Bidirectional Encoder Representations from
Transformers*). A stack of encoders. A `[CLS]` token is prepended; its
final embedding is the usual handle for classification (sentiment, etc.).
The model sees the whole sentence in both directions.

```
  [CLS] my teddy bear is cute
                 │
                 ▼
        ┌────────────────┐
        │  N × Encoder   │
        └────────┬───────┘
                 │
                 ▼
        ┌────────────────┐
        │ Linear+Softmax │
        └────────┬───────┘
                 │
                 ▼
             positive
```

**Decoder-only — GPT** (*Generative Pre-trained Transformer*). A stack of
decoders. Autoregressive: each new token is conditioned only on what came
before. Every task is framed as text-in, text-out.

```
  [BOS] my teddy bear is
                 │
                 ▼
        ┌────────────────┐
        │  N × Decoder   │
        └────────┬───────┘
                 │
                 ▼
        ┌────────────────┐
        │ Linear+Softmax │
        └────────┬───────┘
                 │
                 ▼
               cute
```

Almost every current LLM (GPT series, DeepSeek, Mistral, Gemma, and this
tree's TinyStories net) is decoder-only.

**Encoder-decoder — T5** and friends. Still autoregressive at generation
time, closer to the original translation Transformer.

---

## 3. Large language models

### 3.1 What "large" means

An **LLM** is a Transformer with strong NLP behavior, typically **billions
of parameters**, trained on a huge text corpus. "Large" is about parameter
count and data, not about being a chatbot.

**Mixture of Experts (MoE).** Most weights sit idle for any one token. A
gate `G` routes the token to a handful of expert FFNs `E[1] .. E[n]`:

```
          ┌─── E1 (off)
          │
  x ──► G ┼─── E2 (on) ──► mix ──► yhat
          │
          └─── En (off)
```

```
moe(x):
    gates = G(x)                       # usually sparse: few entries > 0
    yhat  = 0
    for i in 1..n:
        yhat += gates[i] * E[i](x)     # skipped experts contribute 0
    return yhat
```

Training cost stays high (all experts exist), but **inference** only runs
the chosen experts. Expert parallelism (§6.2) puts different `E[i]` on
different devices.

### 3.2 Prompting

**Context length** is the maximum token count the model can take at once
(tens of thousands to millions). Quality often drops as the window fills —
**context rot**.

**Decoding / sampling.** The model outputs a score (logit) `x[i]` per
vocab id. Temperature `T` reshapes the distribution before sampling:

```
softmax_T(x, T):
    for i in vocab:
        p[i] = exp(x[i] / T)
    p = p / sum(p)
    return p
```

```
  T ≪ 1 (greedy)              T ≫ 1 (flat)

  p │     ┃                   p │  ┃ ┃ ┃ ┃ ┃
    │     ┃                     │  ┃ ┃ ┃ ┃ ┃
    │  ┃  ┃  ┃                  │  ┃ ┃ ┃ ┃ ┃
    └────────── x               └────────── x
```

| `T` | shape | effect |
|-----|-------|--------|
| `T → 0` | sharp peak | greedy, deterministic |
| `T = 1` | raw softmax | default sample |
| `T > 1` | flatter | more random / "creative" |

This tree: `-t 0` is argmax; `-t 1` samples; `-p` is nucleus sampling
(`llama2.md` §5).

```
sample(logits, T, p_nucleus):
    if T == 0:
        return argmax(logits)
    p = softmax_T(logits, T)
    keep the smallest set of ids whose p sums to p_nucleus
    return draw from that set
```

---

## 4. Training

Three stages, in order: **pretrain** on raw text, **finetune** on the
task, **preference-tune** so answers match what people want. Reasoning
models add extra compute at train time or at test time.

### 4.1 Pretraining

**Cross-entropy (CE)** punishes the model when it puts low probability
`p[i]` on the true next token `i` (`y[i] = 1` for that token, else 0):

```
cross_entropy(y, p):                    # V = vocab size
    loss = 0
    for i in 1..V:
        loss -= y[i] * log(p[i])
    return loss
```

**Scaling laws:** loss and downstream scores improve as a power law in
**model size**, **data**, and **compute** — until you hit a data or
optimization wall.

### 4.2 Finetuning

**Supervised Fine-Tuning (SFT)** continues training on high-quality
input → output pairs for the end task. When those pairs are instructions
and answers, this is **instruction tuning**.

**Parameter-Efficient Fine-Tuning (PEFT)** updates only a small add-on
instead of every weight. **LoRA** (*Low-Rank Adaptation*) freezes the
base `W0` and learns two thin matrices `A`, `B` of rank `r << d`:

```
  ┌─────────────────┐         ┌───┐   ┌───────────┐
  │   W  (d × k)    │   ≈     │ B │ × │     A     │   +  frozen W0
  │                 │         │d×r│   │   r × k   │
  └─────────────────┘         └───┘   └───────────┘
```

```
lora_forward(x):
    return x @ W0 + x @ B @ A          # W0 frozen; only A, B trained
```

Other PEFT tricks: prefix tuning, inserted adapter layers.

### 4.3 Preference tuning

A **Reward Model (RM)** scores how well an output `yhat` matches
desired behavior given prompt `x`.

**Best-of-N (BoN)** / rejection sampling: generate `N` answers, keep
the one the RM likes most.

```
  ┌───┐     ┌───┐     ┌──────────────────┐     ┌────┐
  │ x │────►│ f │────►│ yhat_1 .. yhat_N │────►│ RM │────► best k
  └───┘     └───┘     └──────────────────┘     └────┘
```

```
best_of_n(x, f, RM, N):
    candidates = [f(x) for _ in 1..N]
    scores     = [RM(x, yhat) for yhat in candidates]
    return candidates[argmax(scores)]
```

**Reinforcement Learning from Human Feedback (RLHF)** uses that RM as
the reward and updates the policy `f`:

```
  ┌───┐     ┌───┐     ┌──────┐     ┌────┐     ┌──────────┐
  │ x │────►│ f │────►│ yhat │────►│ RM │────►│ r(x,yhat)│
  └───┘     └───┘     └──────┘     └────┘     └────┬─────┘
              ▲                                    │
              └────────────────────────────────────┘
                         update f
```

```
rlhf_step(x, f, RM):
    yhat   = f(x)
    reward = RM(x, yhat)
    update f to raise P(yhat | x) when reward is high
```

**Direct Preference Optimization (DPO)** skips the separate RM + RL loop
and trains on preference pairs in one supervised step.

### 4.4 Reasoning

**Chain-of-Thought (CoT):** the model writes intermediate steps before
the final answer. That extra trace is often what makes math, code, and
logic work.

A **reasoning model** is trained or prompted to emit those traces.
Two ways to buy more of them:

| kind | what you spend | what you get |
|------|----------------|--------------|
| **Train-time scaling** | more RL steps | the model *learns* to write CoT |
| **Test-time scaling** | longer CoT at inference ("Wait", extra passes) | the same weights *think longer* |

```
  train-time                 test-time
  performance                performance
      │   ╱                      │   ╱
      │  ╱                       │  ╱
      │ ╱                        │ ╱
      └────── RL steps           └────── CoT length
```

**On-Policy Distillation (OPD):** sample trajectories from the student,
have a stronger teacher provide a **token-level** target on those same
tokens. Denser than a single sequence-level reward.

```
opd_step(student, teacher, prompt):
    trajectory = student.generate(prompt)     # on-policy tokens
    for each token t in trajectory:
        target = teacher.dist(t | prefix)     # dense, token-level
        train student toward target
```

---

## 5. Reinforcement learning with LLMs

### 5.1 Setup

| RL noun | in an LLM |
|---------|-----------|
| agent / policy `pi` | the language model; next-token distribution |
| state `s` | prompt + tokens generated so far |
| action `a` | the next sampled token |
| reward `R` | score of the finished response (or a verifiable check) |

**Policy gradient** methods push up the probability of actions that led
to high return `R`. Raw `R` is noisy, so a **baseline** `b(s)`
(often a value function) is subtracted: you reinforce `R - b(s)`, the
part that was *better than expected*. **REINFORCE** is the textbook
algorithm.

```
reinforce(pi, s, a, R, b):
    advantage = R - b(s)               # better than expected?
    pi[a | s] += lr * advantage * grad log pi[a | s]
```

### 5.2 PPO

A **value function** estimates expected future reward from a state (or
state-action pair).

**Proximal Policy Optimization (PPO)** raises reward while clipping how
far the new policy may move from the old one, which limits **reward
hacking**.

```
ppo_loss(theta, states, actions, advantages):
    loss = 0
    for t, (s, a, Ahat) in enumerate(...):
        r = pi_theta[a | s] / pi_old[a | s]
        unclipped = r * Ahat
        clipped   = clip(r, 1 - eps, 1 + eps) * Ahat
        loss += min(unclipped, clipped)
    return mean(loss)
```

`Ahat` is the advantage (how much better this action was than the
baseline).

### 5.3 GRPO

**Verifiable rewards** come from a checker, not a learned RM: exact
match, unit tests, a proof kernel.

**Group Relative Policy Optimization (GRPO)** samples a group of `G`
responses for the same prompt and sets the advantage from the group's
own mean and std — no separate value model:

```
grpo_step(pi, pi_ref, prompt, G, beta):
    responses = [pi.sample(prompt) for _ in 1..G]
    R = [verifiable_reward(y) for y in responses]
    Ahat = (R - mean(R)) / std(R)      # group-relative advantage

    loss = 0
    for i in 1..G:
        for t in tokens of responses[i]:
            r = pi[a_t | s_t] / pi_old[a_t | s_t]
            unclipped = r * Ahat[i]
            clipped   = clip(r, 1 - eps, 1 + eps) * Ahat[i]
            loss += min(unclipped, clipped)
    loss = loss / G
    loss -= beta * KL(pi || pi_ref)    # stay near the reference
    return loss
```

The KL term keeps the policy near a reference model. **Dr. GRPO**
corrects length bias. **DAPO** retunes clipping and sampling for
stability and exploration.

---

## 6. LLM systems

### 6.1 Attention kernels

**Flash Attention** is mathematically the same attention, laid out for
the GPU: do the matmuls in fast **SRAM**, write the result once to slow
**HBM**. Less memory, higher throughput.

```
  ┌─────────────────────────────────────────┐
  │  GPU                                    │
  │   ┌─────────────┐     ┌───────────────┐ │
  │   │ SRAM (fast) │     │ HBM (slow)    │ │
  │   │  Q,K,V tiles│────►│  write once   │ │
  │   │  softmax    │     │  output       │ │
  │   └─────────────┘     └───────────────┘ │
  └─────────────────────────────────────────┘
```

**Paged Attention** stores the KV cache in fixed-size pages (like OS
virtual memory). That cuts fragmentation and lets many sequences share
the same prompt prefix.

```
  sequence A:  [page 0] [page 1] [page 2]
  sequence B:  [page 0] [page 3]          ← page 0 shared if same prefix
```

### 6.2 Distributed training

Split work across devices in four ways (real training runs mix them):

| parallelism | what is split |
|-------------|---------------|
| **Data** | replicate the whole model; split the batch |
| **Tensor** | split a single layer's matmul across devices |
| **Pipeline** | consecutive layers on consecutive devices |
| **Expert** | different MoE experts on different devices |

```
  data          tensor         pipeline        expert
  ┌───┐ ┌───┐   ┌───┬───┐      ┌───┐           ┌─ E1
  │ M │ │ M │   │ layer │      │ L1│──┐        ├─ E2
  │   │ │   │   │ L │ R │      ├───┤  │ GPU0   ├─ E3
  └───┘ └───┘   └───┴───┘      │ L2│──┘        └─ E4
  GPU0  GPU1     one layer     ├───┤
  split batch    split matmul  │ L3│──┐ GPU1
                               └───┘  ┘
```

### 6.3 Inference

**KV cache.** At step `pos`, attention needs K and V from `0..pos`.
Store them; do not recompute the prompt every token. Prompt caching
reuses that store when the same prefix comes back.

This tree's cache is `layers × seq × kv_dim` floats per K and per V
(`llama2.md` §3).

```
forward_one(token, pos):
    Q, K, V = project(token)
    cache[layer, pos] = K, V
    attn = softmax(Q · cache.K[0..pos] / sqrt(head))
    return attn · cache.V[0..pos]
```

**Prefill vs decode**

```
  prefill (parallel)              decode (one by one)
  ┌─────────────────────┐         ┌────┐ ┌────┐ ┌────┐
  │ t0 t1 t2 ... tN     │         │tN+1│ │tN+2│ │tN+3│
  │ fill KV cache       │   ──►   └────┘ └────┘ └────┘
  └─────────────────────┘           sequential
```

| phase | work | parallelism |
|-------|------|-------------|
| **Prefill** | whole prompt, fill the KV cache | all prompt tokens at once |
| **Decode** | one new token, append to cache | sequential |

**Speculative decoding.** A small **draft** model proposes several
tokens; the big **target** model checks them in one forward pass. Cheap
proposals, one expensive verify, instead of one expensive token at a
time.

```
  ┌────────────┐   propose t1 t2 t3 t4     ┌────────────┐
  │ small draft│──────────────────────────►│ big target │
  └────────────┘                           └─────┬──────┘
                                                 │ one forward
                                                 ▼
                                          accept prefix, reject rest
```

```
speculative_decode(draft, target, prefix):
    proposed = draft.generate(prefix, k_tokens)
    verified = target.forward(prefix + proposed)   # one pass
    keep the longest prefix where draft == target
    sample one extra token from target at the first mismatch
```

---

## 7. AI agents

### 7.1 Loop

An **AI agent** pursues a goal with (usually several) LLM calls, tools,
and state. The **harness** is everything around the weights: context,
tools, memory, the loop itself (Codex, Claude Code, Pi, …).

**ReAct** (*Reason + Act*) is the usual loop:

```
              ┌──────────────────────────────────┐
              │                                  │
  Input ──► Observe ──► Plan ──► Act ──► ...     │
              ▲                    │             │
              └────────────────────┘             │
                                                 ▼
                                              Output
```

| step | job |
|------|-----|
| **Observe** | say what is known after the last action |
| **Plan** | name the next subtask and which tool |
| **Act** | call an API or fetch from a knowledge base |

```
react(input):
    state = input
    loop:
        obs  = observe(state)          # what is known
        plan = plan(obs)               # next subtask + tool
        if plan is "done":
            return answer
        state = act(plan)              # API or knowledge base
```

Evaluate both **components** (one tool call) and **trajectories** (the
whole chain). That is hard; see §8.2.

### 7.2 Retrieval

| piece | job |
|-------|-----|
| **Retriever** | pick documents: sparse (keywords), dense (embeddings), or hybrid |
| **Reranker** | reorder those hits with a slower, better relevance model |
| **RAG** | *Retrieval-Augmented Generation*: stuff the hits into the prompt, then generate |

```
           ┌──────────────┐
           │ knowledge D  │
           └──────┬───────┘
                  │ retrieve + rerank
  Q ──────────────┼──────────────────► LLM ──► A
                  │
                  ▼
           extra context in the prompt
```

```
rag(question, D):
    hits    = retriever(D, question)
    ranked  = reranker(hits, question)
    prompt  = question + ranked        # augment
    return LLM(prompt)                 # generate
```

RAG is how you answer past the model's training cutoff. Quality is
dominated by **chunking**, **retrieval**, and **how many** chunks you
stuff into the window (context rot again).

---

## 8. Evaluation

### 8.1 LLM-as-a-Judge (LaaJ)

Use an LLM to score an output against written criteria, and to write a
**rationale**. Unlike **ROUGE** (overlap with a reference string), LaaJ
needs no gold text, so it works on open-ended tasks. Correlation with
humans is decent only when the judge itself is strong.

```
  criteria ──┐
             ├──► ┌──────┐ ──► rationale
  item    ───┘    │ LaaJ │
                  └──┬───┘
                     │
                     ▼
                   score
```

```
laaj(item, criteria):
    rationale, score = judge_llm(item, criteria)
    return score, rationale
```

Always check LaaJ against a human sample; the two drift.

Common biases (not a full list):

| bias | problem | mitigation |
|------|---------|------------|
| **Position** | prefers the first of a pair | randomize order, average |
| **Verbosity** | prefers longer answers | length penalty |
| **Self-enhancement** | prefers its own style of output | judge from a different base model |

### 8.2 Agent evaluation

| level | what you measure | typical metrics |
|-------|------------------|-----------------|
| **Component** | retriever, tool picker, one action | accuracy, precision, recall, tool-call success, latency |
| **Trajectory** | the whole observe-plan-act chain | task success, steps / tool calls, error rate, latency, cost |

---

## 9. Diffusion LLMs

### 9.1 Two generation styles

| | **Autoregressive (ARM)** | **Diffusion LLM (dLLM)** |
|--|--------------------------|---------------------------|
| how | one token at a time, left to right | denoise the **whole** sequence, iteratively |
| condition | all previous tokens | current noisy draft of every position |

```
  ARM                         dLLM
  t0 → t1 → t2 → t3           [MASK MASK MASK MASK]
                               │  denoise step
                              [the  MASK cat  MASK]
                               │  denoise step
                              [the  big  cat  sat ]
```

Two dLLM flavors:

- **Continuous:** denoise embedding vectors, then map to discrete tokens.
- **Discrete:** denoise in token space. Dominant today, usually as
  **masked diffusion** (progressively unmask).

### 9.2 Training

**Objective:** reconstruct clean tokens from a corrupted copy at a
random noise level.

**Forward process:** add noise, e.g. replace a growing fraction of tokens
with `[MASK]`.

```
train_step(clean):
    noise_level = sample_uniform()
    noisy = forward_corrupt(clean, noise_level)   # e.g. more [MASK]
    pred  = model(noisy, noise_level)
    loss  = cross_entropy(clean, pred)            # reconstruct originals
```

### 9.3 Inference

Start from a masked (or noisy) sequence. Predict, keep some tokens,
remask the rest, repeat until the sequence is clean.

A **decoding schedule** decides which predictions to accept at each
step: faster vs better.

```
diffuse_generate(prompt):
    seq = fully_masked(length)
    for step in decoding_schedule:
        pred = model(seq)
        keep  = schedule.accept(pred, step)    # high-confidence tokens
        seq[keep] = pred[keep]
        seq[~keep] = MASK                      # remask the rest
    return seq
```

Because order is not forced left-to-right, dLLMs can **infill** and
generate in arbitrary order.

---

## 10. This tree: TinyStories llama

`llama2.md` is the code-level walkthrough. This table is the concept
map.

| idea in this note | here |
|-------------------|------|
| Subword tokenizer / BPE (§1.1) | `tokenizer.cc`, `tok512.model`, vocab 512 |
| Embedding table (§1.2) | `embedding[token]` → 64-d vector |
| Attention formula (§2.1) | `softmax(Q · K[:pos] / sqrt(head))` |
| GQA (§2.1) | 8 query heads, 4 KV heads |
| Decoder-only GPT (§2.3) | 5-layer decoder stack, no encoder |
| RoPE (§2.2) | `RoPE(Q, K, pos)` each layer |
| Next-token CE pretraining (§4.1) | weights already trained (TinyStories 260K) |
| Temperature sampling (§3.2) | `-t`, `-p` nucleus |
| KV cache, prefill vs decode (§6.3) | prompt is forced through `forward()` first; then sample |
| Int8 inference | Q8_0 groups of 4, not a cheatsheet topic |

It is **not** a chatbot, not instruction-tuned, not RLHF'd. It predicts
the next TinyStories token until `-n` steps are done.

One layer, matching `llama2.md` §3:

```
                    x (64)
                     │
            ┌────────┼────────┐
            │        ▼        │
            │     RMSNorm     │
            │        │        │
            │    Q K V+RoPE   │
            │        │        │
            │    attention    │
            │        │        │
            │       Wo        │
            │        │        │
            └──────►add       │
                     │        │
            ┌────────┼────────┐
            │        ▼        │
            │     RMSNorm     │
            │        │        │
            │  W1, W3, SiLU   │
            │        │        │
            │       W2        │
            │        │        │
            └──────►add ──────┘
                     │
                     x
```

Read next: [llama2.md](llama2.md) (one forward pass, int8, sampler).
Then this note §11–§14, then the code: `main` → `generate` → `forward`.

---

## 11. Weight files: this tree vs GGUF

Three different files show up when people say "the model". They are
not interchangeable.

```
  this tree (aibox)                         typical local host

  ┌─────────────────────┐                   ┌─────────────────────┐
  │ stories260K.q80.bin │  weights only     │  something.gguf     │
  │  llama2.c "ak42" v2 │                   │  weights + tokenizer│
  └──────────▲──────────┘                   │  + hyperparams      │
             │                              └──────────▲──────────┘
  ┌──────────┴──────────┐                              │
  │   tok512.model      │  vocab only        one file, one runtime
  │   SentencePiece     │                   (llama.cpp / Ollama /
  └─────────────────────┘                    LM Studio, …)
             │
             ▼
  ┌─────────────────────┐
  │ llama.cc            │  this binary
  │ tokenizer.cc        │  is NOT ggml llama.cpp
  └─────────────────────┘
```

| file | what it holds | who reads it |
|------|---------------|--------------|
| `*.q80.bin` / llama2.c checkpoint | architecture header + Q8_0 weights | this tree's `llama.cc` |
| `*.model` | SentencePiece vocab + merge scores | this tree's `tokenizer.cc` |
| `*.gguf` | architecture + tokenizer + quantized tensors | ggml **llama.cpp**, Ollama, LM Studio |
| HuggingFace `*.safetensors` | full-precision (or bf16) tensors + JSON tokenizer | training / conversion, not this binary |

**Naming trap:** this file is `src/rooibok/bin/aibox/src/llama.cc`. It is a
port of Karpathy's **llama2.c** `runq.c`. Georgi Gerganov's **llama.cpp**
is a different project. llama.cpp speaks GGUF. This binary does not.

### 11.1 Concept: a checkpoint is a layout, not "the model"

A checkpoint is a **byte layout** the loader knows how to slice into
named tensors. Same trained numbers can live in three layouts:

```
  HuggingFace safetensors          llama2.c .bin             GGUF
  ───────────────────────          ──────────────            ────
  config.json + tokenizer.json     256-byte header           metadata KV
  model-00001-of-00002.safetensors packed Q8_0 blobs         tensor table
  (bf16 / fp16 / fp32)             no tokenizer inside       tokenizer inside
```

```
convert_story:
    train  ──►  safetensors                  # what trainers write
    pack   ──►  stories260K.q80.bin          # this tree
    pack   ──►  something.Q4_K_M.gguf        # local-host runtimes
```

This tree **cannot** open a GGUF. A GGUF runtime **cannot** open
`stories260K.q80.bin`. You pick a file that matches the loader.

### 11.2 This tree: llama2.c `ak42` v2 (`.q80.bin`)

`read_checkpoint` in `llama.cc` expects:

```
  offset
  0        ┌──────────────────────────────┐
           │ magic uint32 = 0x616b3432    │  ASCII "ak42"
  4        │ version int32 = 2            │
  8        │ Config                       │  7 × int32, see below
           │   dim, hidden_dim, n_layers  │
           │   n_heads, n_kv_heads        │
           │   vocab_size, seq_len        │
  36       │ shared_classifier  uint8     │  1 = reuse token embed as Wcls
  37       │ group_size GS      int32     │  260K uses 4
           │ (pad)                        │
  256      ├──────────────────────────────┤  header_size = 256
           │ rms_att_weight  fp32         │  [n_layers * dim]
           │ rms_ffn_weight  fp32         │  [n_layers * dim]
           │ rms_final_weight fp32        │  [dim]
           │ q_tokens   Q8_0              │  [vocab * dim]
           │ wq[layer]  Q8_0              │  Q, K, V, O projections
           │ wk[layer]  Q8_0              │
           │ wv[layer]  Q8_0              │
           │ wo[layer]  Q8_0              │
           │ w1[layer]  Q8_0              │  SwiGLU FFN
           │ w2[layer]  Q8_0              │
           │ w3[layer]  Q8_0              │
           │ wcls       Q8_0              │  omitted if shared_classifier
           └──────────────────────────────┘
```

TinyStories 260K values:

| field | value | meaning |
|-------|-------|---------|
| `dim` | 64 | residual-stream width |
| `hidden_dim` | 172 | SwiGLU inner width |
| `n_layers` | 5 | stacked decoder blocks |
| `n_heads` | 8 | query heads |
| `n_kv_heads` | 4 | GQA: 2 query heads share one KV |
| `vocab_size` | 512 | must match `tok512.model` |
| `seq_len` | 512 | KV cache depth / max `-n` |
| `GS` | 4 | int8 group size (`hidden_dim=172` is not a multiple of 64) |

On disk each Q8_0 matrix is:

```
  q[0..n)     int8     the values
  s[0..n/GS)  fp32     one scale per group

  float w[i] ≈ q[i] * s[i / GS]
```

Rooibok `fread`s the whole file into RAM. Upstream llama2.c `mmap`s it.
bootfs `mmap` was unreliable here, so the port copies.

### 11.3 GGUF (what a local host actually loads)

**GGUF** (*GPT-Generated Unified Format*) is ggml's single-file
container. One `.gguf` holds:

1. **Metadata** — architecture name, layer counts, RoPE base, chat
   template, quantization type, tokenizer model, BOS/EOS ids.
2. **Tokenizer** — piece strings, scores, types (normal / control /
   byte / unused). No separate `*.model` needed at run time.
3. **Tensors** — named, typed, aligned blobs (`blk.0.attn_q.weight`,
   `token_embd.weight`, …).

```
  GGUF
  ┌─────────────────────────────────────────────┐
  │ magic "GGUF"     version                    │
  │ n_tensors        n_kv                       │
  │ metadata KV                                 │
  │   general.architecture = "llama"            │
  │   llama.block_count, llama.embedding_length │
  │   tokenizer.ggml.model = "llama"            │
  │   tokenizer.ggml.tokens / scores / types    │
  │   tokenizer.ggml.bos_token_id               │
  │   general.file_type = Q4_K_M                │
  │ tensor table: name, dims, type, offset      │
  │ (alignment pad)                             │
  │ tensor blobs                                │
  └─────────────────────────────────────────────┘
```

```
load_gguf(path):
    magic, version = read_header(path)
    assert magic == "GGUF"
    kv      = read_metadata()          # architecture, tokenizer, file_type
    tensors = read_tensor_table()      # names + byte offsets
    mmap or read the blobs
    build KV cache from kv["llama.block_count"], context length, …
```

Quantization in GGUF is a **per-tensor type**, not one global int8.
Common `file_type` values:

| type | ~bits/weight | idea |
|------|----------------|------|
| F16 / BF16 | 16 | reference quality, huge |
| Q8_0 | ~8.5 | int8 + scale per 32; close to this tree's Q8_0 |
| Q6_K | ~6.6 | k-quant, near-Q8 quality |
| Q5_K_M | ~5.7 | good quality, still compact |
| Q4_K_M | ~4.8 | usual default for local hosts |
| Q4_K_S / Q4_0 | ~4.0–4.5 | smaller, more loss |
| Q3_K_M / Q2_K | ~2.5–3.5 | last resort, or huge MoE |
| IQ4_XS / IQ3_XXS | even less | importance-matrix quants; smaller, often slower on CPU |

**K-quants** mix block scales so important weights keep more bits.
**I-quants** need an importance matrix (`imatrix`) from a calibration
set; smaller files, runtime support varies.

The tokenizer living *inside* GGUF is why `llama.cpp` takes one `-m
file.gguf` and this tree takes two paths (`kCheckpoint`, `kTokenizer`).

---

## 12. `*.model` — SentencePiece tokenizer

A SentencePiece **`tokenizer.model`** is a protobuf `ModelProto`. It is
**not** weights. It is the vocab the trainer used: piece strings, merge
scores, BOS/EOS ids.

This tree ships `meta/tok512.model` (512 pieces) and loads it from
`/boot/aibox/tok512.model`.

### 12.1 Concept: vocab must match the embedding table

`forward()` indexes `token_embedding_table[token * dim]`. If `encode()`
emits an id the checkpoint never trained, you get garbage (or a crash).
So:

```
  tok512.model  vocab_size  ──must equal──►  Config.vocab_size in .q80.bin
```

GGUF avoids this class of bug by storing both in one file. This tree
checks the count at load (`pieces.size() != vocab_size` is fatal).

### 12.2 Two on-disk layouts `tokenizer.cc` accepts

`build_tokenizer` switches on the path suffix:

```
build_tokenizer(t, path, vocab_size):
    if path ends with ".model":
        LoadModel(...)                 # protobuf SentencePiece
    else:
        LoadBin(...)                   # llama2.c tokenizer.bin
```

**`.model` (what we ship)** — protobuf wire format, parsed by hand
(no libprotobuf). Fields used:

```
  ModelProto
    field 1  pieces[]     each: piece=1 (string), score=2 (float32)
    field 2  trainer_spec
               field 26 bos_id     default 1
               field 27 eos_id     default 2
```

After parse:

```
  for n in 0..vocab_size-1:
      if n == bos_id:  vocab[n] = "\n<s>\n"
      if n == eos_id:  vocab[n] = "\n</s>\n"
      else:            replace U+2581 (▁) with ASCII space
      vocab_scores[n] = score
```

SentencePiece marks a word boundary with `▁` (U+2581). llama2.c
stores that as a leading space, so decode prints `" hello"` not
`"▁hello"`.

**`tokenizer.bin` (llama2.c export)** — no protobuf:

```
  max_token_length  int32
  for i in 0..vocab_size-1:
      score  float32
      len    int32
      bytes  len
```

Same in-memory `Tokenizer` either way:

```
  Tokenizer
    vocab[id]          → piece string
    vocab_scores[id]   → BPE merge priority
    sorted_vocab       → pieces sorted, for bsearch in encode
    byte_pieces[256]   → raw bytes for "<0xHH>" decode
    max_token_length
```

### 12.3 What encode / decode *mean*

```
  text  ──encode──►  ids in 0..vocab_size-1  ──forward──►  logits
  ids   ──decode──►  UTF-8 pieces            ──printf──►  text
```

Encode is **lossy in theory** (unknown bytes become `byte+3` fallback
ids) and **deterministic**. Decode of those ids should round-trip the
UTF-8 we can represent. BOS is id `1`; EOS is id `2`; a dummy leading
space is inserted so the first word gets the same `▁` treatment as later
words (SentencePiece convention).

Full encode loop: §14.

---

## 13. `llama.cc` walkthrough

This file is the whole inference engine: load, one transformer step,
sample, generate loop. No chat. No GGUF. No `-m` flag — paths are
baked in:

```
  kCheckpoint = "/boot/aibox/stories260K.q80.bin"
  kTokenizer  = "/boot/aibox/tok512.model"
```

### 13.1 Objects

```
  Transformer
    config     dim, heads, layers, vocab, seq_len, …
    weights    QuantizedTensor tables + fp32 rmsnorms
    state      scratch + KV cache for one generate()
    data       whole checkpoint bytes in RAM

  QuantizedTensor
    q[]        int8
    s[]        fp32 scale per GS values

  Sampler
    temperature, topp, rng, vocab_size
```

`RunState` is the working set of **one** `forward()`:

| buffer | length | job |
|--------|--------|-----|
| `x` | `dim` | residual stream |
| `xb`, `xb2` | `dim` | attention / FFN branch |
| `hb`, `hb2` | `hidden_dim` | SwiGLU pair |
| `q` | `dim` | queries |
| `k`, `v` | `kv_dim` | keys / values this step |
| `att` | `n_heads * seq_len` | scores |
| `logits` | `vocab_size` | next-token scores |
| `key_cache`, `value_cache` | `layers * seq * kv_dim` | past K/V |

### 13.2 `main` → generate

```
main(argc, argv):
    parse -t -p -s -n and the rest as prompt
    build_transformer(&t, kCheckpoint)           # fread .q80.bin
    build_tokenizer(&tok, kTokenizer, vocab)     # parse .model
    build_sampler(&s, vocab, temperature, topp, seed)
    generate(&t, &tok, &s, prompt, steps)
    free everything
```

```
  llama "Once upon a time"
           │
           ▼
  ┌────────────────────────────────────────────┐
  │ main                                       │
  │   build_transformer  .q80.bin              │
  │   build_tokenizer    tok512.model          │
  │   build_sampler      -t -p -s              │
  └────────────────────┬───────────────────────┘
                       │
                       ▼
  ┌────────────────────────────────────────────┐
  │ generate                                   │
  │   encode(prompt, bos=1, eos=0) → ids       │
  │   token = ids[0]                           │
  │   for pos in 0 .. steps-1:                 │
  │       logits = forward(token, pos)         │
  │       if pos still in prompt:              │
  │           next = ids[pos+1]    # force     │
  │       else:                                │
  │           next = sample(logits)            │
  │       if next == BOS: break                │
  │       printf(decode(token, next))          │
  │       token = next                         │
  └────────────────────────────────────────────┘
```

**Why force the prompt?** Attention at the first *sampled* token must
have seen `"Once upon a time"` in the KV cache. Feeding prompt ids
without sampling is the **prefill** phase (§6.3). After the last prompt
id, every step is **decode**.

```
  pos:  0      1      2      3      4      5
       BOS → Once → upon → a    → time → ??? → ???
       └────────── prompt, forced ────────┘  └── sampled ──┘
```

Generation also stops if the model emits BOS (`1`): that id delimits
sequences in this checkpoint.

### 13.3 `forward(token, pos)` — one id through 5 layers

```
forward(t, token, pos):
    x = token_embedding_table[token]             # dim=64 floats

    for layer in 0..4:
        xb = rmsnorm(x, rms_att[layer])
        quantize(xb) → xq
        Q = matmul(xq, wq[layer])                # dim
        K = matmul(xq, wk[layer])                # kv_dim
        V = matmul(xq, wv[layer])                # kv_dim
        rope(Q, K, pos)                          # rotate pairs by pos
        cache[layer, pos] = K, V

        for head in 0..7:
            kv_head = head / kv_mul              # GQA: kv_mul = 8/4 = 2
            for t in 0..pos:
                att[t] = (Q_head · K_cache[t, kv_head]) / sqrt(head_size)
            softmax(att[0..pos])
            xb_head = Σ att[t] * V_cache[t, kv_head]

        x += matmul(quantize(xb), wo[layer])     # residual

        xb = rmsnorm(x, rms_ffn[layer])
        h1 = matmul(quantize(xb), w1[layer])
        h3 = matmul(quantize(xb), w3[layer])
        h  = silu(h1) * h3                       # SwiGLU
        x += matmul(quantize(h), w2[layer])      # residual

    x = rmsnorm(x, rms_final)
    logits = matmul(quantize(x), wcls)           # 512 scores
    return logits
```

Hot path is `matmul`: int8 dot per group of `GS`, then scale.

```
matmul(xout, x_q8, w_q8, n, d):          # W is (d, n), x is (n,)
    for i in 0..d-1:
        acc = 0
        for j in 0, GS, 2*GS, …:
            ival = 0
            for k in 0..GS-1:
                ival += x.q[j+k] * w.q[i*n + j+k]
            acc += ival * w.s[(i*n+j)/GS] * x.s[j/GS]
        xout[i] = acc
```

Activations are quantized **just before** each matmul (`quantize`), so
both operands are Q8_0. RMSNorm weights stay fp32.

### 13.4 Sampler (`-t` `-p` `-s`)

```
sample(sampler, logits):
    if temperature == 0:
        return argmax(logits)                    # -t 0, deterministic
    logits /= temperature
    p = softmax(logits)
    coin = rng()                                 # -s seeds this
    if topp <= 0 or topp >= 1:
        return draw(p, coin)
    return nucleus(p, topp, coin)                # -p 0.9 default
```

Nucleus: sort by probability, keep the shortest prefix whose mass
exceeds `topp`, draw from that prefix. TinyStories 260K is small —
greedy (`-t 0`) is the least surprising.

### 13.5 Rooibok-only: `llama_expf` / `llama_silu`

Musl `expf` on this board can hang. Softmax and SwiGLU use a clamped
Taylor `llama_expf` instead. RoPE still calls libm `cosf` / `sinf` /
`powf`.

---

## 14. `tokenizer.cc` walkthrough

### 14.1 Load

```
build_tokenizer(t, path, vocab_size):
    alloc vocab[vocab_size], vocab_scores[vocab_size]
    byte_pieces[i] = single byte i               # "<0xHH>" fallback
    open path
    if suffix == ".model":
        read whole file
        LoadModel: protobuf pieces + bos/eos ids
        rewrite vocab[bos], vocab[eos]
        U+2581 → ' '
    else:
        LoadBin: max_token_length, then (score, len, bytes)*
    sorted_vocab is built lazily on first encode
```

### 14.2 `encode` — greedy BPE

```
encode(t, text, bos, eos, tokens, n):
    if bos:  append 1                            # BOS
    if text nonempty:
        append id_of(" ")                        # dummy prefix (▁)

    # 1. UTF-8 characters → longest vocab piece, else raw bytes+3
    for each UTF-8 character c in text:
        if c is in vocab:
            append that id
        else:
            for each byte b of c:
                append (b + 3)                   # byte fallback

    # 2. merge adjacent pairs while a pair exists in vocab
    loop:
        best = pair (i, i+1) with highest vocab_scores[id_of(piece_i + piece_i+1)]
        if no pair in vocab: break
        tokens[i] = that id
        delete tokens[i+1]

    if eos:  append 2
```

Worked example, vocab contains `"h"`, `"i"`, `"hi"` with
`score("hi")` high:

```
  "hi"
    bytes          h  i
    lookup         "h" "i"          ids  [?,  h,  i]   (+ BOS, dummy space)
    merge "h"+"i"  "hi" is in vocab
    result         [BOS, dummy, hi]
```

`sorted_vocab` is `qsort`ed by piece string so `str_lookup` is
`bsearch`. Merge is greedy: at each step the **highest score** pair
wins, not the longest. That matches how SentencePiece / llama2.c
trained the vocab.

### 14.3 `decode` / `safe_printf`

```
decode(t, prev, token):
    piece = vocab[token]
    if prev == BOS and piece starts with ' ':
        piece += 1                               # drop the dummy space
    if piece matches "<0xHH>":
        piece = that raw byte
    return piece

safe_printf(piece):
    skip empty
    skip single non-printable non-space bytes
    printf("%s", piece)
```

`generate` calls `decode(tokenizer, token, next)` then `safe_printf`.
The `prev_token` argument is what strips the SentencePiece leading
space after BOS so you do not print a blank at the start of the story.

---

## 15. Choosing a GGUF for a local host

This section is for a **normal machine** running llama.cpp / Ollama /
LM Studio. It does not apply to this tree's `llama` binary (that always
loads TinyStories Q8_0).

A GGUF pick is four decisions: **family**, **size**, **quant**,
**finetune**. Get any of them wrong and you either OOM, crawl, or get
a completion model when you wanted a chat model.

```
  pick_gguf(host):
      family  = architecture your runtime supports     # llama, qwen, gemma, …
      size    = biggest param-count that fits RAM/VRAM
      quant   = highest quality that still fits
      tune    = Instruct/Chat if you want an assistant, else base
      check chat template, license, context length
      download one file, run a 128-token probe
```

### 15.1 Family (architecture)

The filename and the GGUF metadata `general.architecture` must be
something your runtime implements (`llama`, `qwen2`, `qwen3`, `gemma`,
`phi3`, `mistral`, `deepseek2`, …). A GGUF for an architecture the
binary does not know will fail at load, even if the quant looks
familiar.

MoE families (Mixtral, Qwen-MoE, DeepSeek-V3-style) store **all**
experts on disk. RAM is still roughly "full weight file + KV cache",
not "one expert". Only compute is sparse.

### 15.2 Size vs memory

You need **weights + KV cache + activations + runtime** in RAM (CPU)
or VRAM (GPU). A usable rule:

```
bytes_weight ≈ n_params * bits_per_weight / 8
bytes_kv     ≈ 2 * n_layers * n_kv_heads * head_dim
                 * seq_len * bytes_per_elem * batch
need         ≈ bytes_weight + bytes_kv + ~1–2 GiB overhead
```

`bytes_per_elem` is 2 for fp16 KV (common) or 1 for q8 KV.

Worked 7B-class, GQA, 32 layers, 8 KV heads, head_dim 128, 4k context,
fp16 KV, batch 1:

```
  weights Q4_K_M  ≈ 7e9 * 4.8 / 8  ≈ 4.2 GiB
  KV cache        ≈ 2 * 32 * 8 * 128 * 4096 * 2  ≈ 0.5 GiB
  total           ≈ 5–6 GiB
```

Double the context → double the KV. A 32k window on the same 7B is
several extra GiB; that is often what OOMs, not the weights.

Rough **weight-only** sizes (one file; add KV on top):

| params | Q4_K_M | Q5_K_M | Q8_0 | F16 |
|--------|--------|--------|------|-----|
| 1–3B | ~1–2 GiB | ~1.5–2.5 | ~2–3.5 | ~2–6 |
| 7–9B | ~4–6 | ~5–7 | ~7–10 | ~14–18 |
| 14B | ~8–10 | ~10–12 | ~15 | ~28 |
| 32B | ~18–20 | ~22 | ~34 | ~64 |
| 70B | ~40 | ~48 | ~75 | ~140 |

CPU-only: count **system RAM**. GPU: count **VRAM**; leftovers can
sit in RAM if the runtime offloads (`-ngl` in llama.cpp). Unified
memory (Apple, some AMD) is one pool.

Leave headroom. If the file is 7 GiB and you have 8 GiB, it will
thrash. Aim for weights + KV + 2 GiB < RAM.

### 15.3 Quant (quality vs size)

Default for a first local install: **Q4_K_M**.

```
  need max quality, RAM is plenty     →  Q8_0 or Q6_K
  want the usual tradeoff             →  Q4_K_M
  almost fits, shave a bit            →  Q4_K_S or Q5_K_M (if Q4_K_M was quality)
  70B on a 24 GiB GPU                 →  Q3_K_M / IQ3, expect loss
  TinyStories-scale / debug           →  Q8_0 (this tree's idea)
```

Do **not** pick Q2_K / IQ2 for a 7B and expect useful answers. Tiny
quants need **large** models so the remaining bits still represent
something.

Prefer **K-quants** (`Q4_K_M`) over old `Q4_0` when both exist.
I-quants (`IQ4_XS`) are smaller; check your llama.cpp version knows
them, and expect slower CPU tokens/s than K-quants of the same size.

Probe after download:

```
  # llama.cpp-style; not this tree's llama
  llama-cli -m model.Q4_K_M.gguf -p "Once upon a time" -n 128
```

If output is broken at Q4 but fine at Q6, the model is quant-sensitive
(small models and some MoEs are). Bump one step.

### 15.4 Finetune / template

| in the name | what you get |
|-------------|--------------|
| `Instruct`, `Chat`, `it`, `Instruct-GGUF` | assistant; needs the **chat template** in the GGUF |
| no suffix / `base` / `pt` | raw completion (this tree's TinyStories is this kind) |
| `Coder` / `Code` | code-heavy SFT |
| `abliterated` / uncensored | community finetune; quality varies |

A base GGUF with no template will not "chat". An Instruct GGUF with
the wrong template (Llama-3 vs ChatML vs Gemma) will ignore your
system prompt or emit control tokens as text. Ollama and LM Studio
read `tokenizer.chat_template` from the GGUF; raw llama.cpp needs
`-in-prefix` / a `--chat-template` that matches.

### 15.5 A short decision list

```
  1. Runtime installed?  llama.cpp / Ollama / LM Studio
  2. Architecture it supports?  (read GGUF general.architecture)
  3. RAM/VRAM budget  =  physical - 2 GiB - OS
  4. Pick largest param count whose Q4_K_M weights + KV(your context) < budget
  5. If quality is the goal and you still have 30% RAM free, bump to Q5_K_M / Q6_K
  6. Instruct vs base, matching chat template
  7. License you can actually use
  8. Run 128 tokens. If garbage, bump quant or pick another finetune
```

**This tree:** skip all of that. The host command is always

```
  llama Once upon a time
  llama -n 16 -t 0 Once upon a time
```

and the files are always `/boot/aibox/stories260K.q80.bin` +
`/boot/aibox/tok512.model`. See [llama2.md](llama2.md) for the
layer-level diagrams that match `forward()`.

---

EVERYDAY'S A HUSTLE.

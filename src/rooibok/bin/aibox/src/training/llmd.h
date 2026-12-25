// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Tiny GPT-2-style trainer for the host `llmd` demo.
// Port of llm.c train_gpt2.c (MIT, Karpathy) — CPU fp32, no CUDA, no OpenMP.
//
// This is not Llama (no RoPE / RMSNorm / SwiGLU). One layer:
//
//   x
//   │
//   LN → QKV matmul → causal attn → proj ─┐
//   │                                     │
//   +◄────────────────────────────────────┘
//   │
//   LN → FC (4C) → GELU → proj ───────────┐
//   │                                     │
//   +◄────────────────────────────────────┘
//
// Shapes: B batch, T time, C channels, V vocab, L layers, NH heads.
// Train RAM ≈ 4 * P + 2 * A floats  (weights, grads, Adam m/v, acts, act-grads).

#ifndef SRC_ROOIBOK_BIN_AIBOX_SRC_TRAINING_LLMD_H_
#define SRC_ROOIBOK_BIN_AIBOX_SRC_TRAINING_LLMD_H_

#include <stddef.h>
#include <stdint.h>

#define LLMD_NUM_PARAMETER_TENSORS 16
#define LLMD_NUM_ACTIVATION_TENSORS 23

// Refuse to malloc a train workspace bigger than this (host is 512 MiB).
#define LLMD_MAX_TRAIN_BYTES (64u * 1024u * 1024u)

typedef struct {
    int max_seq_len;
    int vocab_size;
    int padded_vocab_size;
    int num_layers;
    int num_heads;
    int channels;
} GPTConfig;

typedef struct {
    float* wte;      // (V, C)
    float* wpe;      // (maxT, C)
    float* ln1w;     // (L, C)
    float* ln1b;     // (L, C)
    float* qkvw;     // (L, 3C, C)
    float* qkvb;     // (L, 3C)
    float* attprojw; // (L, C, C)
    float* attprojb; // (L, C)
    float* ln2w;     // (L, C)
    float* ln2b;     // (L, C)
    float* fcw;      // (L, 4C, C)
    float* fcb;      // (L, 4C)
    float* fcprojw;  // (L, C, 4C)
    float* fcprojb;  // (L, C)
    float* lnfw;     // (C)
    float* lnfb;     // (C)
} ParameterTensors;

typedef struct {
    float* encoded;     // (B, T, C)
    float* ln1;         // (L, B, T, C)
    float* ln1_mean;    // (L, B, T)
    float* ln1_rstd;    // (L, B, T)
    float* qkv;         // (L, B, T, 3C)
    float* atty;        // (L, B, T, C)
    float* preatt;      // (L, B, NH, T, T)
    float* att;         // (L, B, NH, T, T)
    float* attproj;     // (L, B, T, C)
    float* residual2;   // (L, B, T, C)
    float* ln2;         // (L, B, T, C)
    float* ln2_mean;    // (L, B, T)
    float* ln2_rstd;    // (L, B, T)
    float* fch;         // (L, B, T, 4C)
    float* fch_gelu;    // (L, B, T, 4C)
    float* fcproj;      // (L, B, T, C)
    float* residual3;   // (L, B, T, C)
    float* lnf;         // (B, T, C)
    float* lnf_mean;    // (B, T)
    float* lnf_rstd;    // (B, T)
    float* logits;      // (B, T, V)
    float* probs;       // (B, T, V)
    float* losses;      // (B, T)
} ActivationTensors;

typedef struct {
    GPTConfig config;
    ParameterTensors params;
    size_t param_sizes[LLMD_NUM_PARAMETER_TENSORS];
    float* params_memory;
    size_t num_parameters;
    ParameterTensors grads;
    float* grads_memory;
    float* m_memory;
    float* v_memory;
    ActivationTensors acts;
    size_t act_sizes[LLMD_NUM_ACTIVATION_TENSORS];
    float* acts_memory;
    size_t num_activations;
    ActivationTensors grads_acts;
    float* grads_acts_memory;
    int batch_size;
    int seq_len;
    int* inputs;
    int* targets;
    float mean_loss;
} GPT;

void gpt_fill_parameter_sizes(size_t* param_sizes, GPTConfig config);
void gpt_fill_activation_sizes(size_t* act_sizes, GPTConfig config, int B, int T);
size_t gpt_count(const size_t* sizes, int n);
size_t gpt_train_bytes(size_t num_parameters, size_t num_activations);

// Random Gaussian init. Returns 0, or -1 on a size/config error (nothing
// allocated) or a later malloc failure (call gpt_free).
int gpt_init(GPT* model, GPTConfig config, int B, int T, uint64_t rng_seed);
void gpt_forward(GPT* model, int* inputs, int* targets, size_t B, size_t T);
void gpt_zero_grad(GPT* model);
void gpt_backward(GPT* model);
void gpt_update(GPT* model, float learning_rate, float beta1, float beta2,
                float eps, float weight_decay, int t);
void gpt_free(GPT* model);

#endif  // SRC_ROOIBOK_BIN_AIBOX_SRC_TRAINING_LLMD_H_

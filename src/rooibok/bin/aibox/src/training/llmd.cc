// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// llmd — host educational GPT trainer. Port of llm.c train_gpt2.c (MIT).
//
//   llmd
//     load /boot/aibox/llmd_tokens.bin + tok512.model
//     gpt_init()            random weights, ~3 MiB workspace
//     for step in 1..N:
//       tokenloader_next()  B*T ids + next-token targets
//       gpt_forward()       encoder → L × (LN, attn, GELU MLP) → CE loss
//       gpt_backward()      reverse
//       gpt_update()        AdamW
//       print loss
//     sample a few tokens (greedy)
//
// TinyStories 260K class: V=512 C=64 L=2 NH=8 B=1 T=32. Not Llama.
// Host 512 MiB; this demo is ~3 MiB. GPT-2 124M will not fit (see llmd.md).

#include "src/rooibok/bin/aibox/src/tokenizer.h"
#include "src/rooibok/bin/aibox/src/training/dataloader.h"
#include "src/rooibok/bin/aibox/src/training/llmd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>


static const char kTokens[] = "/boot/aibox/llmd_tokens.bin";
static const char kTokenizer[] = "/boot/aibox/tok512.model";

static const int kVocab = 512;
static const int kLayers = 2;
static const int kChannels = 64;
static const int kHeads = 8;
static const int kBatch = 1;
static const int kSeq = 32;
static const int kDefaultSteps = 20;
static const int kSampleToks = 16;
static const float kLr = 1e-3f;

static void error_usage(void) {
    fprintf(stderr, "Usage:   llmd [options]\n");
    fprintf(stderr, "Example: llmd\n");
    fprintf(stderr, "         llmd -n 8\n");
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  -n <int>  training steps, default %d\n", kDefaultSteps);
    fprintf(stderr, "  -s <int>  rng seed, default 1337\n");
    fprintf(stderr, "  -t <int>  sample tokens after train, default %d\n", kSampleToks);
    exit(EXIT_FAILURE);
}

static int argmax(const float* v, int n) {
    int best = 0;
    float bestv = v[0];
    for (int i = 1; i < n; i++) {
        if (v[i] > bestv) {
            bestv = v[i];
            best = i;
        }
    }
    return best;
}

int main(int argc, char* argv[]) {
    int steps = kDefaultSteps;
    unsigned long long rng_seed = 1337;
    int sample_toks = kSampleToks;

    int i = 1;
    while (i < argc) {
        if (argv[i][0] == '-' && argv[i][1] != '\0' && argv[i][2] == '\0') {
            if (i + 1 >= argc) {
                error_usage();
            }
            char flag = argv[i][1];
            char* val = argv[i + 1];
            if (flag == 'n') {
                steps = atoi(val);
            } else if (flag == 's') {
                rng_seed = (unsigned long long)atoi(val);
            } else if (flag == 't') {
                sample_toks = atoi(val);
            } else {
                error_usage();
            }
            i += 2;
            continue;
        }
        error_usage();
    }
    if (steps < 1) {
        steps = 1;
    }
    if (sample_toks < 0) {
        sample_toks = 0;
    }
    if (sample_toks > kSeq) {
        sample_toks = kSeq;
    }

    GPTConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.max_seq_len = kSeq;
    cfg.vocab_size = kVocab;
    cfg.padded_vocab_size = kVocab;
    cfg.num_layers = kLayers;
    cfg.num_heads = kHeads;
    cfg.channels = kChannels;

    GPT model;
    if (gpt_init(&model, cfg, kBatch, kSeq, rng_seed) != 0) {
        return EXIT_FAILURE;
    }
    size_t train_bytes = gpt_train_bytes(model.num_parameters, model.num_activations);
    fprintf(stderr, "[llmd] L=%d C=%d V=%d B=%d T=%d\n", kLayers, kChannels, kVocab, kBatch, kSeq);
    fprintf(stderr, "num_parameters: %zu\n", model.num_parameters);
    fprintf(stderr, "num_activations: %zu\n", model.num_activations);
    fprintf(stderr, "train workspace: %zu bytes (%.2f MiB)\n", train_bytes,
            (double)train_bytes / (1024.0 * 1024.0));

    TokenLoader loader;
    tokenloader_init(&loader, kTokens, (size_t)kBatch, (size_t)kSeq);
    for (size_t i = 0; i < loader.num_tokens; i++) {
        if (loader.all[i] >= (uint16_t)kVocab) {
            fprintf(stderr, "llmd: token %zu id %u >= V=%d\n", i, loader.all[i], kVocab);
            return EXIT_FAILURE;
        }
    }
    fprintf(stderr, "train tokens: %zu  batches: %zu\n", loader.num_tokens, loader.num_batches);

    Tokenizer tokenizer;
    build_tokenizer(&tokenizer, kTokenizer, kVocab);

    struct timespec start, end;
    for (int step = 0; step < steps; step++) {
        clock_gettime(CLOCK_REALTIME, &start);
        tokenloader_next(&loader);
        gpt_forward(&model, loader.inputs, loader.targets, (size_t)kBatch, (size_t)kSeq);
        gpt_zero_grad(&model);
        gpt_backward(&model);
        gpt_update(&model, kLr, 0.9f, 0.999f, 1e-8f, 0.0f, step + 1);
        clock_gettime(CLOCK_REALTIME, &end);
        long ms = (end.tv_sec - start.tv_sec) * 1000 +
                  (end.tv_nsec - start.tv_nsec) / 1000000;
        fprintf(stderr, "step %d/%d  loss %.4f  (%ld ms)\n", step + 1, steps, model.mean_loss, ms);
    }

    if (sample_toks > 0) {
        int* gen = (int*)calloc((size_t)kBatch * (size_t)kSeq, sizeof(int));
        if (!gen) {
            fprintf(stderr, "llmd: malloc sample\n");
            return EXIT_FAILURE;
        }
        // BOS=1, same as llama encode(..., bos=1, ...). Print sample_toks
        // generated pieces (not counting BOS).
        gen[0] = 1;
        printf("--- sample ---\n");
        fflush(stdout);
        int prev = 1;
        int printed = 0;
        for (int t = 1; t <= sample_toks && t < kSeq; t++) {
            gpt_forward(&model, gen, NULL, (size_t)kBatch, (size_t)kSeq);
            float* probs = model.acts.probs + (t - 1) * model.config.padded_vocab_size;
            int next = argmax(probs, model.config.vocab_size);
            gen[t] = next;
            char* piece = decode(&tokenizer, prev, next);
            safe_printf(piece);
            fflush(stdout);
            prev = next;
            printed++;
        }
        printf("\n");
        fflush(stdout);
        fprintf(stderr, "tokens: %d\n", printed);
        free(gen);
    }

    tokenloader_free(&loader);
    free_tokenizer(&tokenizer);
    gpt_free(&model);
    return 0;
}

// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// One-file token loader. llm.c DataLoader stripped of glob / MPI / shuffle.
//
// File layout (llm.c gpt-2 format):
//   header[256] int32   magic=20240520  version=1  ntok=header[2]
//   then ntok uint16 token ids
//
// A batch is B*T+1 consecutive ids. inputs = ids[0 .. B*T),
// targets = ids[1 .. B*T]  (next-token prediction).

#ifndef SRC_ROOIBOK_BIN_AIBOX_SRC_TRAINING_DATALOADER_H_
#define SRC_ROOIBOK_BIN_AIBOX_SRC_TRAINING_DATALOADER_H_

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LLMD_DATA_HEADER_SIZE 256
#define LLMD_DATA_MAGIC 20240520

typedef struct {
    size_t B;
    size_t T;
    size_t num_tokens;
    size_t num_batches;
    size_t cursor;  // next batch index in 0 .. num_batches
    uint16_t* all;  // whole file in RAM (tiny demo dump)
    int* inputs;    // (B*T)
    int* targets;   // (B*T)
} TokenLoader;

static void tokenloader_die(const char* msg) {
    fprintf(stderr, "llmd: %s\n", msg);
    exit(EXIT_FAILURE);
}

static void tokenloader_init(TokenLoader* loader, const char* path, size_t B, size_t T) {
    memset(loader, 0, sizeof(*loader));
    loader->B = B;
    loader->T = T;

    FILE* f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "llmd: couldn't open %s\n", path);
        exit(EXIT_FAILURE);
    }
    int header[LLMD_DATA_HEADER_SIZE];
    if (fread(header, sizeof(int), LLMD_DATA_HEADER_SIZE, f) != LLMD_DATA_HEADER_SIZE) {
        tokenloader_die("short data header");
    }
    if (header[0] != LLMD_DATA_MAGIC) {
        tokenloader_die("bad data magic (want 20240520)");
    }
    if (header[1] != 1) {
        tokenloader_die("bad data version (want 1)");
    }
    int64_t ntok = header[2];
    if (ntok < (int64_t)(B * T + 1)) {
        tokenloader_die("not enough tokens for one batch");
    }
    loader->num_tokens = (size_t)ntok;
    loader->all = (uint16_t*)malloc((size_t)ntok * sizeof(uint16_t));
    if (!loader->all) {
        tokenloader_die("malloc tokens");
    }
    if (fread(loader->all, sizeof(uint16_t), (size_t)ntok, f) != (size_t)ntok) {
        tokenloader_die("short token payload");
    }
    fclose(f);

    // Sliding windows of B*T, step B*T (non-overlapping), need +1 for targets.
    loader->num_batches = (loader->num_tokens - 1) / (B * T);
    if (loader->num_batches < 1) {
        tokenloader_die("num_batches < 1");
    }
    loader->inputs = (int*)malloc(B * T * sizeof(int));
    loader->targets = (int*)malloc(B * T * sizeof(int));
    if (!loader->inputs || !loader->targets) {
        tokenloader_die("malloc batch");
    }
    loader->cursor = 0;
}

static void tokenloader_next(TokenLoader* loader) {
    size_t BT = loader->B * loader->T;
    size_t start = loader->cursor * BT;
    if (start + BT + 1 > loader->num_tokens) {
        loader->cursor = 0;
        start = 0;
    }
    for (size_t i = 0; i < BT; i++) {
        loader->inputs[i] = (int)loader->all[start + i];
        loader->targets[i] = (int)loader->all[start + i + 1];
    }
    loader->cursor++;
}

static void tokenloader_free(TokenLoader* loader) {
    free(loader->all);
    free(loader->inputs);
    free(loader->targets);
}

#endif  // SRC_ROOIBOK_BIN_AIBOX_SRC_TRAINING_DATALOADER_H_

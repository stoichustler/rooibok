// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Port of llama2.c tokenizer.py export + run.c BPE encode/decode.
// tokenizer.py is Llama 2 Community License (Meta). run.c is MIT.
//
// encode:  UTF-8 text -> token ids  (greedy BPE merges)
// decode:  token id   -> UTF-8 piece
// Diagrams: HOWITWORKS.md §1.

#ifndef SRC_ROOIBOK_BIN_AIBOX_SRC_TOKENIZER_H_
#define SRC_ROOIBOK_BIN_AIBOX_SRC_TOKENIZER_H_

#include <stdint.h>

typedef struct {
  char* str;
  int id;
} TokenIndex;

typedef struct {
  char** vocab;                 // id -> piece string  (vocab_size of them)
  float* vocab_scores;        // merge priority for BPE
  TokenIndex* sorted_vocab;   // pieces sorted for bsearch in encode
  int vocab_size;
  unsigned int max_token_length;
  unsigned char byte_pieces[512];  // "<0xHH>" fallback decode
} Tokenizer;

// Load llama2.c tokenizer.bin or SentencePiece tokenizer.model.
void build_tokenizer(Tokenizer* t, const char* tokenizer_path, int vocab_size);
void free_tokenizer(Tokenizer* t);
char* decode(Tokenizer* t, int prev_token, int token);
void encode(Tokenizer* t, char* text, int8_t bos, int8_t eos, int* tokens, int* n_tokens);
void safe_printf(char* piece);

#endif  // SRC_ROOIBOK_BIN_AIBOX_SRC_TOKENIZER_H_

// Copyright 2026 The Fuchsia Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// tokenizer.bin loader and BPE encode/decode: llama2.c run.c (MIT).
// tokenizer.model export: llama2.c tokenizer.py, Llama 2 Community License
// (c) Meta Platforms, Inc. and affiliates.
//
// encode() loop (HOWITWORKS.md):
//   1. optional BOS id 1
//   2. each UTF-8 character -> longest vocab piece (or raw bytes + 3)
//   3. while some adjacent pair exists in vocab, merge the pair with
//      the highest vocab_scores[id]
// decode() is vocab[id], with a leading space stripped after BOS.

#include "src/rooibok/bin/aibox/src/tokenizer.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

bool ReadVarint(const uint8_t*& p, const uint8_t* end, uint64_t* out) {
  uint64_t x = 0;
  int shift = 0;
  while (p < end) {
    uint8_t b = *p++;
    x |= (uint64_t)(b & 0x7f) << shift;
    if ((b & 0x80) == 0) {
      *out = x;
      return true;
    }
    shift += 7;
    if (shift > 63) {
      return false;
    }
  }
  return false;
}

bool SkipField(const uint8_t*& p, const uint8_t* end, int wire) {
  if (wire == 0) {
    uint64_t v;
    return ReadVarint(p, end, &v);
  }
  if (wire == 1) {
    if (p + 8 > end) {
      return false;
    }
    p += 8;
    return true;
  }
  if (wire == 2) {
    uint64_t n;
    if (!ReadVarint(p, end, &n) || p + n > end) {
      return false;
    }
    p += n;
    return true;
  }
  if (wire == 5) {
    if (p + 4 > end) {
      return false;
    }
    p += 4;
    return true;
  }
  return false;
}

// SentencePiece U+2581 (▁) is the word-boundary marker; llama2.c stores space.
void ReplaceU2581(std::string* s) {
  std::string out;
  out.reserve(s->size());
  for (size_t i = 0; i < s->size();) {
    if (i + 2 < s->size() && (unsigned char)(*s)[i] == 0xe2 &&
        (unsigned char)(*s)[i + 1] == 0x96 && (unsigned char)(*s)[i + 2] == 0x81) {
      out.push_back(' ');
      i += 3;
    } else {
      out.push_back((*s)[i]);
      i++;
    }
  }
  *s = std::move(out);
}

bool LoadBin(Tokenizer* t, FILE* file, int vocab_size) {
  if (fread(&t->max_token_length, sizeof(int), 1, file) != 1) {
    return false;
  }
  int len = 0;
  for (int i = 0; i < vocab_size; i++) {
    if (fread(t->vocab_scores + i, sizeof(float), 1, file) != 1) {
      return false;
    }
    if (fread(&len, sizeof(int), 1, file) != 1) {
      return false;
    }
    if (len < 0) {
      return false;
    }
    t->vocab[i] = (char*)malloc((size_t)len + 1);
    if (!t->vocab[i]) {
      return false;
    }
    if (len > 0 && fread(t->vocab[i], (size_t)len, 1, file) != 1) {
      return false;
    }
    t->vocab[i][len] = '\0';
  }
  return true;
}

// ModelProto.pieces = 1; each SentencePiece: piece=1, score=2, type=3.
// TrainerSpec bos_id=26, eos_id=27 (defaults 1, 2). Pieces may precede the
// trainer spec, so rewrite BOS/EOS after the whole file is parsed.
bool LoadModel(Tokenizer* t, const uint8_t* data, size_t size, int vocab_size) {
  const uint8_t* p = data;
  const uint8_t* end = data + size;
  int bos_id = 1;
  int eos_id = 2;
  std::vector<std::string> pieces;
  std::vector<float> scores;

  while (p < end) {
    uint64_t tag;
    if (!ReadVarint(p, end, &tag)) {
      return false;
    }
    int field = (int)(tag >> 3);
    int wire = (int)(tag & 7);
    if (field == 1 && wire == 2) {
      uint64_t nbyte;
      if (!ReadVarint(p, end, &nbyte) || p + nbyte > end) {
        return false;
      }
      const uint8_t* sp = p;
      const uint8_t* spend = p + nbyte;
      p += nbyte;

      std::string piece;
      float score = 0.0f;
      while (sp < spend) {
        uint64_t stag;
        if (!ReadVarint(sp, spend, &stag)) {
          return false;
        }
        int sfield = (int)(stag >> 3);
        int swire = (int)(stag & 7);
        if (sfield == 1 && swire == 2) {
          uint64_t plen;
          if (!ReadVarint(sp, spend, &plen) || sp + plen > spend) {
            return false;
          }
          piece.assign((const char*)sp, (size_t)plen);
          sp += plen;
        } else if (sfield == 2 && swire == 5) {
          if (sp + 4 > spend) {
            return false;
          }
          memcpy(&score, sp, 4);
          sp += 4;
        } else if (!SkipField(sp, spend, swire)) {
          return false;
        }
      }
      pieces.push_back(std::move(piece));
      scores.push_back(score);
    } else if (field == 2 && wire == 2) {
      uint64_t nbyte;
      if (!ReadVarint(p, end, &nbyte) || p + nbyte > end) {
        return false;
      }
      const uint8_t* tp = p;
      const uint8_t* tend = p + nbyte;
      p += nbyte;
      while (tp < tend) {
        uint64_t ttag;
        if (!ReadVarint(tp, tend, &ttag)) {
          return false;
        }
        int tfield = (int)(ttag >> 3);
        int twire = (int)(ttag & 7);
        if (twire == 0) {
          uint64_t v;
          if (!ReadVarint(tp, tend, &v)) {
            return false;
          }
          if (tfield == 26) {
            bos_id = (int)v;
          } else if (tfield == 27) {
            eos_id = (int)v;
          }
        } else if (!SkipField(tp, tend, twire)) {
          return false;
        }
      }
    } else if (!SkipField(p, end, wire)) {
      return false;
    }
  }

  if ((int)pieces.size() != vocab_size) {
    fprintf(stderr, "tokenizer.model pieces %zu != vocab_size %d\n", pieces.size(), vocab_size);
    return false;
  }

  unsigned int max_len = 0;
  for (int n = 0; n < vocab_size; n++) {
    std::string piece = pieces[n];
    if (n == bos_id) {
      piece = "\n<s>\n";
    } else if (n == eos_id) {
      piece = "\n</s>\n";
    } else {
      ReplaceU2581(&piece);
    }
    t->vocab[n] = (char*)malloc(piece.size() + 1);
    if (!t->vocab[n]) {
      return false;
    }
    memcpy(t->vocab[n], piece.data(), piece.size());
    t->vocab[n][piece.size()] = '\0';
    t->vocab_scores[n] = scores[n];
    if (piece.size() > max_len) {
      max_len = (unsigned int)piece.size();
    }
  }
  t->max_token_length = max_len;
  return true;
}

}  // namespace

int compare_tokens(const void* a, const void* b) {
  return strcmp(((const TokenIndex*)a)->str, ((const TokenIndex*)b)->str);
}

void build_tokenizer(Tokenizer* t, const char* tokenizer_path, int vocab_size) {
  t->vocab_size = vocab_size;
  t->vocab = (char**)malloc((size_t)vocab_size * sizeof(char*));
  t->vocab_scores = (float*)malloc((size_t)vocab_size * sizeof(float));
  t->sorted_vocab = NULL;
  if (!t->vocab || !t->vocab_scores) {
    fprintf(stderr, "malloc failed!\n");
    exit(EXIT_FAILURE);
  }
  memset(t->vocab, 0, (size_t)vocab_size * sizeof(char*));
  for (int i = 0; i < 256; i++) {
    t->byte_pieces[i * 2] = (unsigned char)i;
    t->byte_pieces[i * 2 + 1] = '\0';
  }

  FILE* file = fopen(tokenizer_path, "rb");
  if (!file) {
    fprintf(stderr, "couldn't load %s\n", tokenizer_path);
    exit(EXIT_FAILURE);
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fprintf(stderr, "failed read\n");
    exit(EXIT_FAILURE);
  }
  long sz = ftell(file);
  if (sz < 0) {
    fprintf(stderr, "failed read\n");
    exit(EXIT_FAILURE);
  }
  rewind(file);

  bool ok = false;
  const char* ext = strrchr(tokenizer_path, '.');
  bool as_model = ext && strcmp(ext, ".model") == 0;
  if (as_model) {
    std::vector<uint8_t> buf((size_t)sz);
    if (sz > 0 && fread(buf.data(), (size_t)sz, 1, file) != 1) {
      fprintf(stderr, "failed read\n");
      exit(EXIT_FAILURE);
    }
    ok = LoadModel(t, buf.data(), buf.size(), vocab_size);
  } else {
    ok = LoadBin(t, file, vocab_size);
  }
  fclose(file);
  if (!ok) {
    fprintf(stderr, "failed to parse %s\n", tokenizer_path);
    exit(EXIT_FAILURE);
  }
}

void free_tokenizer(Tokenizer* t) {
  if (t->vocab) {
    for (int i = 0; i < t->vocab_size; i++) {
      free(t->vocab[i]);
    }
  }
  free(t->vocab);
  free(t->vocab_scores);
  free(t->sorted_vocab);
}

char* decode(Tokenizer* t, int prev_token, int token) {
  char* piece = t->vocab[token];
  if (prev_token == 1 && piece[0] == ' ') {
    piece++;
  }
  unsigned char byte_val;
  if (sscanf(piece, "<0x%02hhX>", &byte_val) == 1) {
    piece = (char*)t->byte_pieces + byte_val * 2;
  }
  return piece;
}

void safe_printf(char* piece) {
  if (piece == NULL) {
    return;
  }
  if (piece[0] == '\0') {
    return;
  }
  if (piece[1] == '\0') {
    unsigned char byte_val = piece[0];
    if (!(isprint(byte_val) || isspace(byte_val))) {
      return;
    }
  }
  printf("%s", piece);
}

int str_lookup(char* str, TokenIndex* sorted_vocab, int vocab_size) {
  TokenIndex tok;
  tok.str = str;
  tok.id = 0;
  TokenIndex* res =
      (TokenIndex*)bsearch(&tok, sorted_vocab, (size_t)vocab_size, sizeof(TokenIndex), compare_tokens);
  return res != NULL ? res->id : -1;
}

// Greedy BPE: bytes -> pieces -> merge pairs by score until nothing merges.
void encode(Tokenizer* t, char* text, int8_t bos, int8_t eos, int* tokens, int* n_tokens) {
  if (text == NULL) {
    fprintf(stderr, "cannot encode NULL text\n");
    exit(EXIT_FAILURE);
  }

  if (t->sorted_vocab == NULL) {
    t->sorted_vocab = (TokenIndex*)malloc((size_t)t->vocab_size * sizeof(TokenIndex));
    for (int i = 0; i < t->vocab_size; i++) {
      t->sorted_vocab[i].str = t->vocab[i];
      t->sorted_vocab[i].id = i;
    }
    qsort(t->sorted_vocab, (size_t)t->vocab_size, sizeof(TokenIndex), compare_tokens);
  }

  char* str_buffer = (char*)malloc((t->max_token_length * 2 + 1 + 2) * sizeof(char));
  size_t str_len = 0;
  *n_tokens = 0;

  if (bos) {
    tokens[(*n_tokens)++] = 1;
  }

  if (text[0] != '\0') {
    int dummy_prefix = str_lookup((char*)" ", t->sorted_vocab, t->vocab_size);
    tokens[(*n_tokens)++] = dummy_prefix;
  }

  for (char* c = text; *c != '\0'; c++) {
    if ((*c & 0xC0) != 0x80) {
      str_len = 0;
    }
    str_buffer[str_len++] = *c;
    str_buffer[str_len] = '\0';
    if ((*(c + 1) & 0xC0) == 0x80 && str_len < 4) {
      continue;
    }
    int id = str_lookup(str_buffer, t->sorted_vocab, t->vocab_size);
    if (id != -1) {
      tokens[(*n_tokens)++] = id;
    } else {
      for (size_t i = 0; i < str_len; i++) {
        tokens[(*n_tokens)++] = (unsigned char)str_buffer[i] + 3;
      }
    }
    str_len = 0;
  }

  while (1) {
    float best_score = -1e10f;
    int best_id = -1;
    int best_idx = -1;
    for (int i = 0; i < (*n_tokens - 1); i++) {
      sprintf(str_buffer, "%s%s", t->vocab[tokens[i]], t->vocab[tokens[i + 1]]);
      int id = str_lookup(str_buffer, t->sorted_vocab, t->vocab_size);
      if (id != -1 && t->vocab_scores[id] > best_score) {
        best_score = t->vocab_scores[id];
        best_id = id;
        best_idx = i;
      }
    }
    if (best_idx == -1) {
      break;
    }
    tokens[best_idx] = best_id;
    for (int i = best_idx + 1; i < (*n_tokens - 1); i++) {
      tokens[i] = tokens[i + 1];
    }
    (*n_tokens)--;
  }

  if (eos) {
    tokens[(*n_tokens)++] = 2;
  }
  free(str_buffer);
}

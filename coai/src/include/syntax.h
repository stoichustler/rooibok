#pragma once

#include "theme.h"

#include <cstdint>
#include <string>
#include <vector>

enum class Syn : uint8_t {
  Text,
  Comment,
  String,
  Number,
  Keyword,
  Type,
  Punct,
  Ident,
  Preproc,
  Heading,
  Code,
};

Rgb syn_color(Syn s);
extern const char* const kCommonKw[];

// Vim-like: only the line-start state is kept. tok may be null (state walk).
int highlight_line(const std::string& ft, const std::string& line, int state,
                   std::vector<Syn>* tok);

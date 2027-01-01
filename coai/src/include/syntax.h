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
  Disabled,
  Heading,
  Code,
  Alert,  // error / panic / TODO / FIXME — bold + error color
};

Rgb syn_color(Syn s);
bool syn_bold(Syn s);
extern const char* const kCommonKw[];
extern const char* const kCKw[];
extern const char* const kCTy[];
extern const char* const kRsKw[];
extern const char* const kRsTy[];
extern const char* const kMakeKw[];
bool is_code_ft(const std::string& ft);

// Vim-like: only the line-start state is kept. tok may be null (state walk).
int highlight_line(const std::string& ft, const std::string& line, int state,
                   std::vector<Syn>* tok);

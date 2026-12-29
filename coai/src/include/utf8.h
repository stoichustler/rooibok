#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

size_t utf8_decode(const char* s, size_t n, char32_t* out);
size_t utf8_encode(char32_t cp, char out[4]);
size_t utf8_next(const std::string& s, size_t i);
size_t utf8_prev(const std::string& s, size_t i);
int rune_width(char32_t cp);
bool is_cjk(char32_t cp);
bool is_cjk_punct(char32_t cp);
int display_width(const std::string& s, size_t byte_i, int tabstop = 0);
size_t byte_at_width(const std::string& s, int width, int tabstop = 0);

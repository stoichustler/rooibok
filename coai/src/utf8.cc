#include "utf8.h"

size_t utf8_decode(const char* s, size_t n, char32_t* out) {
  if (n == 0) {
    *out = 0;
    return 0;
  }
  auto cont = [](unsigned char c) { return (c & 0xc0) == 0x80; };
  unsigned char c = static_cast<unsigned char>(s[0]);
  if (c < 0x80) {
    *out = c;
    return 1;
  }
  if ((c >> 5) == 0x6 && n >= 2 && cont(static_cast<unsigned char>(s[1]))) {
    *out = ((c & 0x1f) << 6) | (static_cast<unsigned char>(s[1]) & 0x3f);
    return 2;
  }
  if ((c >> 4) == 0xe && n >= 3 && cont(static_cast<unsigned char>(s[1])) &&
      cont(static_cast<unsigned char>(s[2]))) {
    *out = ((c & 0x0f) << 12) | ((static_cast<unsigned char>(s[1]) & 0x3f) << 6) |
           (static_cast<unsigned char>(s[2]) & 0x3f);
    return 3;
  }
  if ((c >> 3) == 0x1e && n >= 4 && cont(static_cast<unsigned char>(s[1])) &&
      cont(static_cast<unsigned char>(s[2])) && cont(static_cast<unsigned char>(s[3]))) {
    *out = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[1]) & 0x3f) << 12) |
           ((static_cast<unsigned char>(s[2]) & 0x3f) << 6) |
           (static_cast<unsigned char>(s[3]) & 0x3f);
    return 4;
  }
  *out = 0xfffd;
  return 1;
}

size_t utf8_encode(char32_t cp, char out[4]) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xc0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3f));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<char>(0xe0 | (cp >> 12));
    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
    out[2] = static_cast<char>(0x80 | (cp & 0x3f));
    return 3;
  }
  out[0] = static_cast<char>(0xf0 | (cp >> 18));
  out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
  out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
  out[3] = static_cast<char>(0x80 | (cp & 0x3f));
  return 4;
}

size_t utf8_next(const std::string& s, size_t i) {
  if (i >= s.size()) return s.size();
  char32_t cp;
  size_t n = utf8_decode(s.data() + i, s.size() - i, &cp);
  return i + (n ? n : 1);
}

size_t utf8_prev(const std::string& s, size_t i) {
  if (i == 0) return 0;
  size_t j = i - 1;
  while (j > 0 && (static_cast<unsigned char>(s[j]) & 0xc0) == 0x80) --j;
  return j;
}

bool is_cjk(char32_t cp) {
  return (cp >= 0x2e80 && cp <= 0x9fff) || (cp >= 0xf900 && cp <= 0xfaff) ||
         (cp >= 0xff00 && cp <= 0xffef) || (cp >= 0x20000 && cp <= 0x2fa1f) ||
         (cp >= 0x30000 && cp <= 0x323af);
}

bool is_cjk_punct(char32_t cp) {
  return cp == U'，' || cp == U'。' || cp == U'、' || cp == U'；' || cp == U'：' || cp == U'！' ||
         cp == U'？' || cp == U'）' || cp == U'】' || cp == U'」' || cp == U'』' || cp == U'…' ||
         cp == U'—' || cp == U'·' || cp == U'》' || cp == U'〉' || cp == U'”' || cp == U'’';
}

int rune_width(char32_t cp) {
  if (cp == 0 || cp < 0x20 || (cp >= 0x7f && cp < 0xa0)) return 0;
  if ((cp >= 0x1100 && cp <= 0x115f) || cp == 0x2329 || cp == 0x232a ||
      (cp >= 0x2e80 && cp <= 0xa4cf && cp != 0x303f) || (cp >= 0xac00 && cp <= 0xd7a3) ||
      (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0xfe10 && cp <= 0xfe19) ||
      (cp >= 0xfe30 && cp <= 0xfe6f) || (cp >= 0xff00 && cp <= 0xff60) ||
      (cp >= 0xffe0 && cp <= 0xffe6) || (cp >= 0x20000 && cp <= 0x2fffd) ||
      (cp >= 0x30000 && cp <= 0x3fffd) || (cp >= 0x1f300 && cp <= 0x1faff)) {
    return 2;
  }
  return 1;
}

static int cell_width(char32_t cp, int col, int tabstop) {
  if (cp == '\t' && tabstop > 0) return tabstop - (col % tabstop);
  return rune_width(cp);
}

int display_width(const std::string& s, size_t byte_i, int tabstop) {
  int w = 0;
  size_t i = 0;
  while (i < byte_i && i < s.size()) {
    char32_t cp;
    size_t n = utf8_decode(s.data() + i, s.size() - i, &cp);
    if (!n) break;
    w += cell_width(cp, w, tabstop);
    i += n;
  }
  return w;
}

size_t byte_at_width(const std::string& s, int width, int tabstop) {
  int w = 0;
  size_t i = 0;
  while (i < s.size()) {
    char32_t cp;
    size_t n = utf8_decode(s.data() + i, s.size() - i, &cp);
    if (!n) break;
    int rw = cell_width(cp, w, tabstop);
    if (w + rw > width) return i;
    w += rw;
    i += n;
    if (w == width) return i;
  }
  return i;
}

#include "syntax.h"

#include <cctype>
#include <cstring>

Rgb syn_color(Syn s) {
  switch (s) {
    case Syn::Comment:
      return {150, 146, 156};
    case Syn::String:
      return {210, 170, 110};
    case Syn::Number:
      return {220, 180, 110};
    case Syn::Keyword:
      return {220, 130, 190};
    case Syn::Type:
      return {110, 190, 220};
    case Syn::Punct:
      return kTheme.text_secondary;
    case Syn::Ident:
      return kTheme.text_primary;
    case Syn::Preproc:
      return {170, 140, 210};
    case Syn::Disabled:
      return {92, 88, 98};
    case Syn::Heading:
      return {220, 130, 190};
    case Syn::Code:
      return {110, 200, 140};
    case Syn::Alert:
      return kTheme.error;
    case Syn::Text:
    default:
      return kTheme.text_primary;
  }
}

bool syn_bold(Syn s) { return s == Syn::Keyword || s == Syn::Alert; }

namespace {

constexpr int kStNorm = 0;
constexpr int kStBlock = 1;
constexpr int kStFence = 2;
constexpr int kStIf0 = 3;     // inside #if 0
constexpr int kStIf0Nest = 4; // nested #if inside #if 0
constexpr size_t kMaxTok = 4096;

bool ident(unsigned char c) { return std::isalnum(c) || c == '_'; }

void paint(std::vector<Syn>* tok, size_t a, size_t b, Syn s) {
  if (!tok) return;
  if (b > tok->size()) b = tok->size();
  if (a >= b) return;
  for (size_t i = a; i < b; ++i) (*tok)[i] = s;
}

bool has(const char* const* tab, const char* w, size_t n) {
  for (int i = 0; tab[i]; ++i) {
    if (std::strlen(tab[i]) == n && std::memcmp(tab[i], w, n) == 0) return true;
  }
  return false;
}

bool eq_ci(const char* a, size_t n, const char* b) {
  size_t i = 0;
  for (; b[i]; ++i) {
    if (i >= n) return false;
    if (std::tolower(static_cast<unsigned char>(a[i])) != static_cast<unsigned char>(b[i]))
      return false;
  }
  return i == n;
}

bool has_ci(const char* const* tab, const char* w, size_t n) {
  for (int i = 0; tab[i]; ++i) {
    if (eq_ci(w, n, tab[i])) return true;
  }
  return false;
}

const char* const kAlert[] = {"abort", "assert", "bug",   "err",     "error", "fail",
                              "failed", "failure", "fatal", "fixme",   "panic", "todo",
                              nullptr};
const char* const kTodo[] = {"fixme", "todo", nullptr};

void paint_todos(const std::string& line, std::vector<Syn>* tok) {
  if (!tok) return;
  size_t b = tok->size();
  if (b > line.size()) b = line.size();
  size_t i = 0;
  while (i < b) {
    unsigned char c = static_cast<unsigned char>(line[i]);
    if (ident(c)) {
      size_t j = i + 1;
      while (j < b && ident(static_cast<unsigned char>(line[j]))) ++j;
      Syn cur = (*tok)[i];
      if ((cur == Syn::Comment || cur == Syn::Text || cur == Syn::Heading) &&
          has_ci(kTodo, line.data() + i, j - i))
        paint(tok, i, j, Syn::Alert);
      i = j;
      continue;
    }
    ++i;
  }
}

}  // namespace

const char* const kCKw[] = {
    "alignas",      "alignof",    "and",         "asm",          "auto",         "bool",
    "break",        "case",       "catch",       "class",        "co_await",     "co_return",
    "co_yield",     "concept",    "const",       "consteval",    "constexpr",    "constinit",
    "continue",     "decltype",   "default",     "delete",       "do",           "else",
    "enum",         "explicit",   "export",      "extern",       "false",        "final",
    "for",          "friend",     "goto",        "if",           "inline",       "mutable",
    "namespace",    "new",        "noexcept",    "not",          "nullptr",      "operator",
    "or",           "override",   "private",     "protected",    "public",       "register",
    "requires",     "restrict",   "return",      "sizeof",       "static",       "static_assert",
    "struct",       "switch",     "template",    "this",         "thread_local", "throw",
    "true",         "try",        "typedef",     "typeid",       "typename",     "union",
    "using",        "virtual",    "volatile",    "while",        "xor",          nullptr};

const char* const kCTy[] = {"char",     "char8_t",  "char16_t", "char32_t", "double",   "float",
                      "int",      "int8_t",   "int16_t",  "int32_t",  "int64_t",  "long",
                      "ptrdiff_t","short",    "signed",   "size_t",   "ssize_t",  "uint8_t",
                      "uint16_t", "uint32_t", "uint64_t", "unsigned", "void",     "wchar_t",
                      nullptr};

const char* const kRsKw[] = {
    "as",       "async",    "await",    "break",  "const",   "continue", "crate",  "dyn",
    "else",     "enum",     "extern",   "false",  "fn",      "for",      "gen",    "if",
    "impl",     "in",       "let",      "loop",   "match",   "mod",      "move",   "mut",
    "pub",      "ref",      "return",   "self",   "Self",    "static",   "struct", "super",
    "trait",    "true",     "try",      "type",   "union",   "unsafe",   "use",    "where",
    "while",    "yield",    nullptr};

const char* const kRsTy[] = {"Box",  "Option", "Result", "Self", "String", "Vec",  "bool", "char",
                       "f32",  "f64",    "i128",   "i16",  "i32",    "i64",  "i8",   "isize",
                       "str",  "u128",   "u16",    "u32",  "u64",    "u8",   "usize", nullptr};

bool is_code_ft(const std::string& ft) {
  return ft == "c" || ft == "cpp" || ft == "objc" || ft == "objcpp" || ft == "rust";
}

namespace {

bool starts_hash(const std::string& line, size_t* hash, size_t* dir) {
  size_t j = 0;
  while (j < line.size() && std::isspace(static_cast<unsigned char>(line[j]))) ++j;
  if (j >= line.size() || line[j] != '#') return false;
  *hash = j;
  ++j;
  while (j < line.size() && std::isspace(static_cast<unsigned char>(line[j]))) ++j;
  *dir = j;
  return true;
}

bool dir_is(const std::string& line, size_t dir, const char* w) {
  size_t n = std::strlen(w);
  if (dir + n > line.size()) return false;
  if (std::memcmp(line.data() + dir, w, n) != 0) return false;
  if (dir + n == line.size()) return true;
  unsigned char c = static_cast<unsigned char>(line[dir + n]);
  return !std::isalnum(c) && c != '_';
}

int if0_value(const std::string& line, size_t dir) {
  size_t j = dir;
  while (j < line.size() && ident(static_cast<unsigned char>(line[j]))) ++j;
  while (j < line.size() && std::isspace(static_cast<unsigned char>(line[j]))) ++j;
  if (j >= line.size()) return -1;
  if (line[j] == '0') {
    size_t k = j;
    while (k < line.size() && line[k] == '0') ++k;
    if (k == line.size() || std::isspace(static_cast<unsigned char>(line[k])) ||
        line[k] == '/' || line[k] == '&')
      return 0;
  }
  if (line[j] >= '1' && line[j] <= '9') return 1;
  return -1;
}

int code_line(const std::string& line, int state, std::vector<Syn>* tok, bool rust, bool cpp) {
  const size_t n = line.size();
  size_t lim = n < kMaxTok ? n : kMaxTok;
  if (tok) tok->assign(lim, Syn::Text);
  size_t i = 0;
  if (!rust && (state == kStIf0 || state == kStIf0Nest)) {
    size_t hash = 0, dir = 0;
    if (starts_hash(line, &hash, &dir)) {
      paint(tok, 0, lim, Syn::Disabled);
      paint(tok, hash, lim, Syn::Preproc);
      if (dir_is(line, dir, "endif")) return state == kStIf0Nest ? kStIf0 : kStNorm;
      if (dir_is(line, dir, "if") || dir_is(line, dir, "ifdef") || dir_is(line, dir, "ifndef"))
        return kStIf0Nest;
      if (state == kStIf0 &&
          (dir_is(line, dir, "else") || dir_is(line, dir, "elif") || dir_is(line, dir, "elifdef") ||
           dir_is(line, dir, "elifndef"))) {
        if ((dir_is(line, dir, "elif") || dir_is(line, dir, "elifdef") ||
             dir_is(line, dir, "elifndef")) &&
            if0_value(line, dir) == 0)
          return kStIf0;
        return kStNorm;
      }
      return state;
    }
    paint(tok, 0, lim, Syn::Disabled);
    return state;
  }
  if (state == kStBlock) {
    size_t end = line.find("*/");
    if (end == std::string::npos) {
      paint(tok, 0, lim, Syn::Comment);
      return kStBlock;
    }
    paint(tok, 0, end + 2, Syn::Comment);
    i = end + 2;
    state = kStNorm;
  }
  if (!rust) {
    size_t hash = 0, dir = 0;
    if (starts_hash(line, &hash, &dir)) {
      paint(tok, 0, hash, Syn::Text);
      paint(tok, hash, lim, Syn::Preproc);
      size_t k = dir;
      while (k < n && ident(static_cast<unsigned char>(line[k]))) ++k;
      if (dir_is(line, dir, "include") || dir_is(line, dir, "embed")) {
        size_t q = k;
        while (q < n && std::isspace(static_cast<unsigned char>(line[q]))) ++q;
        if (q < n && (line[q] == '"' || line[q] == '<')) {
          char end = line[q] == '"' ? '"' : '>';
          size_t e = line.find(end, q + 1);
          size_t to = e == std::string::npos ? n : e + 1;
          paint(tok, q, to, Syn::String);
        }
      } else {
        size_t sl = line.find("//", k);
        size_t bl = line.find("/*", k);
        if (sl != std::string::npos) paint(tok, sl, lim, Syn::Comment);
        if (bl != std::string::npos && (sl == std::string::npos || bl < sl)) {
          size_t e = line.find("*/", bl + 2);
          if (e == std::string::npos) {
            paint(tok, bl, lim, Syn::Comment);
            return kStBlock;
          }
          paint(tok, bl, e + 2, Syn::Comment);
        }
      }
      if ((dir_is(line, dir, "if") || dir_is(line, dir, "elif")) && if0_value(line, dir) == 0)
        return kStIf0;
      return kStNorm;
    }
  }
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(line[i]);
    if (c == '/' && i + 1 < n && line[i + 1] == '/') {
      paint(tok, i, lim, Syn::Comment);
      break;
    }
    if (c == '/' && i + 1 < n && line[i + 1] == '*') {
      size_t end = line.find("*/", i + 2);
      if (end == std::string::npos) {
        paint(tok, i, lim, Syn::Comment);
        return kStBlock;
      }
      paint(tok, i, end + 2, Syn::Comment);
      i = end + 2;
      continue;
    }
    if (rust && c == 'r' && i + 1 < n && (line[i + 1] == '"' || line[i + 1] == '#')) {
      size_t k = i + 1;
      int hashes = 0;
      while (k < n && line[k] == '#') {
        ++hashes;
        ++k;
      }
      if (k < n && line[k] == '"') {
        std::string end = "\"";
        end.append(static_cast<size_t>(hashes), '#');
        size_t e = line.find(end, k + 1);
        size_t j = e == std::string::npos ? n : e + end.size();
        paint(tok, i, j, Syn::String);
        i = j;
        continue;
      }
    }
    if (!rust && c == 'R' && i + 1 < n && line[i + 1] == '"') {
      size_t k = i + 2;
      while (k < n && line[k] != '(' && line[k] != '"') ++k;
      if (k < n && line[k] == '(') {
        std::string end = ")";
        end.append(line, i + 2, k - (i + 2));
        end += '"';
        size_t e = line.find(end, k + 1);
        size_t j = e == std::string::npos ? n : e + end.size();
        paint(tok, i, j, Syn::String);
        i = j;
        continue;
      }
    }
    if (rust && c == '\'') {
      if (i + 1 < n && (ident(static_cast<unsigned char>(line[i + 1])) || line[i + 1] == '\'')) {
        bool chr = i + 2 < n && line[i + 2] == '\'';
        bool esc = i + 1 < n && line[i + 1] == '\\';
        if (!chr && !esc) {
          size_t j = i + 1;
          if (line[j] == '\'') ++j;
          else
            while (j < n && ident(static_cast<unsigned char>(line[j]))) ++j;
          paint(tok, i, j, Syn::Type);
          i = j;
          continue;
        }
      }
    }
    if (c == '"' || c == '\'') {
      size_t j = i + 1;
      while (j < n) {
        if (line[j] == '\\' && j + 1 < n) {
          j += 2;
          continue;
        }
        if (line[j] == static_cast<char>(c)) {
          ++j;
          break;
        }
        ++j;
      }
      paint(tok, i, j, Syn::String);
      i = j;
      continue;
    }
    if (std::isdigit(c)) {
      size_t j = i + 1;
      while (j < n && (std::isxdigit(static_cast<unsigned char>(line[j])) || line[j] == '.' ||
                       line[j] == 'x' || line[j] == 'X' || line[j] == 'b' || line[j] == '_' ||
                       line[j] == 'u' || line[j] == 'U' || line[j] == 'l' || line[j] == 'L'))
        ++j;
      paint(tok, i, j, Syn::Number);
      i = j;
      continue;
    }
    if (ident(c)) {
      size_t j = i + 1;
      while (j < n && ident(static_cast<unsigned char>(line[j]))) ++j;
      const char* w = line.data() + i;
      size_t wn = j - i;
      Syn s = Syn::Ident;
      if (rust) {
        if (has(kRsKw, w, wn)) s = Syn::Keyword;
        else if (has_ci(kAlert, w, wn)) s = Syn::Alert;
        else if (has(kRsTy, w, wn)) s = Syn::Type;
        else if (std::isupper(c)) s = Syn::Type;
      } else {
        if (has(kCKw, w, wn)) s = Syn::Keyword;
        else if (has_ci(kAlert, w, wn)) s = Syn::Alert;
        else if (has(kCTy, w, wn)) s = Syn::Type;
        else if (cpp && std::isupper(c)) s = Syn::Type;
      }
      paint(tok, i, j, s);
      i = j;
      continue;
    }
    if (std::ispunct(c) && tok && i < tok->size()) (*tok)[i] = Syn::Punct;
    ++i;
  }
  return kStNorm;
}

}  // namespace

const char* const kCommonKw[] = {
    "and",      "as",       "async",    "await",    "break",    "case",     "catch",    "class",
    "const",    "continue", "def",      "default",  "defer",    "do",       "elif",     "else",
    "end",      "enum",     "export",   "extends",  "false",    "finally",  "fn",       "for",
    "from",     "func",     "function", "go",       "if",       "impl",     "import",   "in",
    "interface","is",       "lambda",   "let",      "match",    "mod",      "module",   "new",
    "nil",      "none",     "not",      "null",     "or",       "package",  "pass",     "private",
    "pub",      "public",   "return",   "self",     "static",   "struct",   "switch",   "then",
    "this",     "throw",    "true",     "try",      "type",     "typeof",   "unless",   "until",
    "use",      "var",      "void",     "while",    "with",     "yield",    nullptr};

namespace {

int common_line(const std::string& line, int state, std::vector<Syn>* tok) {
  const size_t n = line.size();
  size_t lim = n < kMaxTok ? n : kMaxTok;
  if (tok) tok->assign(lim, Syn::Text);
  size_t i = 0;
  if (state == kStBlock) {
    size_t end = line.find("*/");
    if (end == std::string::npos) {
      paint(tok, 0, lim, Syn::Comment);
      return kStBlock;
    }
    paint(tok, 0, end + 2, Syn::Comment);
    i = end + 2;
    state = kStNorm;
  }
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(line[i]);
    if (c == '/' && i + 1 < n && line[i + 1] == '/') {
      paint(tok, i, lim, Syn::Comment);
      break;
    }
    if (c == '#') {
      paint(tok, i, lim, Syn::Comment);
      break;
    }
    if (c == '/' && i + 1 < n && line[i + 1] == '*') {
      size_t end = line.find("*/", i + 2);
      if (end == std::string::npos) {
        paint(tok, i, lim, Syn::Comment);
        return kStBlock;
      }
      paint(tok, i, end + 2, Syn::Comment);
      i = end + 2;
      continue;
    }
    if (c == '"' || c == '\'' || c == '`') {
      size_t j = i + 1;
      while (j < n) {
        if (line[j] == '\\' && j + 1 < n) {
          j += 2;
          continue;
        }
        if (line[j] == static_cast<char>(c)) {
          ++j;
          break;
        }
        ++j;
      }
      paint(tok, i, j, Syn::String);
      i = j;
      continue;
    }
    if (std::isdigit(c)) {
      size_t j = i + 1;
      while (j < n && (std::isxdigit(static_cast<unsigned char>(line[j])) || line[j] == '.' ||
                       line[j] == 'x' || line[j] == 'X' || line[j] == '_'))
        ++j;
      paint(tok, i, j, Syn::Number);
      i = j;
      continue;
    }
    if (ident(c)) {
      size_t j = i + 1;
      while (j < n && ident(static_cast<unsigned char>(line[j]))) ++j;
      Syn s = has(kCommonKw, line.data() + i, j - i) ? Syn::Keyword : Syn::Ident;
      if (s == Syn::Ident && has_ci(kAlert, line.data() + i, j - i)) s = Syn::Alert;
      if (s == Syn::Ident && std::isupper(c) && j - i > 1) s = Syn::Type;
      paint(tok, i, j, s);
      i = j;
      continue;
    }
    if (std::ispunct(c) && tok && i < tok->size()) (*tok)[i] = Syn::Punct;
    ++i;
  }
  return kStNorm;
}

bool md_fence(const std::string& line, size_t i) {
  if (i + 2 >= line.size()) return false;
  char c = line[i];
  if (c != '`' && c != '~') return false;
  return line[i + 1] == c && line[i + 2] == c;
}

size_t md_close(const std::string& line, size_t i, char m, size_t run) {
  const size_t n = line.size();
  size_t j = i + run;
  while (j + run <= n) {
    if (line[j] == m) {
      size_t k = 0;
      while (j + k < n && line[j + k] == m) ++k;
      if (k >= run) return j + run;
      j += k;
      continue;
    }
    ++j;
  }
  return 0;
}

int md_line(const std::string& line, int state, std::vector<Syn>* tok) {
  const size_t n = line.size();
  size_t lim = n < kMaxTok ? n : kMaxTok;
  if (tok) tok->assign(lim, Syn::Text);
  size_t lead = 0;
  while (lead < n && std::isspace(static_cast<unsigned char>(line[lead]))) ++lead;
  if (state == kStFence) {
    if (md_fence(line, lead)) {
      paint(tok, 0, lim, Syn::Punct);
      return kStNorm;
    }
    paint(tok, 0, lim, Syn::Code);
    return kStFence;
  }
  size_t i = lead;
  if (md_fence(line, i)) {
    paint(tok, i, lim, Syn::Punct);
    return kStFence;
  }
  if (lead < n) {
    char u = line[lead];
    if ((u == '=' || u == '-') && lead + 2 <= n) {
      size_t k = lead;
      while (k < n && line[k] == u) ++k;
      while (k < n && std::isspace(static_cast<unsigned char>(line[k]))) ++k;
      if (k == n) {
        paint(tok, 0, lim, Syn::Heading);
        return kStNorm;
      }
    }
  }
  if (i < n && line[i] == '#') {
    size_t h = i;
    while (h < n && line[h] == '#') ++h;
    if (h - i <= 6 && (h == n || line[h] == ' ' || line[h] == '\t')) {
      paint(tok, 0, lim, Syn::Heading);
      return kStNorm;
    }
  }
  if (i < n && (line[i] == '-' || line[i] == '*' || line[i] == '_')) {
    char hr = line[i];
    int cnt = 0;
    size_t k = i;
    bool only = true;
    while (k < n) {
      if (line[k] == hr) ++cnt;
      else if (line[k] != ' ' && line[k] != '\t') {
        only = false;
        break;
      }
      ++k;
    }
    if (only && cnt >= 3) {
      paint(tok, 0, lim, Syn::Punct);
      return kStNorm;
    }
  }
  while (i < n && line[i] == '>') {
    paint(tok, i, i + 1, Syn::Comment);
    ++i;
    if (i < n && line[i] == ' ') ++i;
  }
  if (i < n && (line[i] == '-' || line[i] == '*' || line[i] == '+') && i + 1 < n &&
      (line[i + 1] == ' ' || line[i + 1] == '\t')) {
    paint(tok, i, i + 1, Syn::Keyword);
    i += 2;
    if (i + 2 < n && line[i] == '[' &&
        (line[i + 1] == ' ' || line[i + 1] == 'x' || line[i + 1] == 'X') && line[i + 2] == ']') {
      paint(tok, i, i + 3, Syn::Type);
      i += 3;
    }
  } else if (i < n && std::isdigit(static_cast<unsigned char>(line[i]))) {
    size_t j = i;
    while (j < n && std::isdigit(static_cast<unsigned char>(line[j]))) ++j;
    if (j < n && (line[j] == '.' || line[j] == ')') && j + 1 < n &&
        (line[j + 1] == ' ' || line[j + 1] == '\t')) {
      paint(tok, i, j + 1, Syn::Number);
      i = j + 2;
    }
  }
  while (i < n) {
    if (line[i] == '`') {
      size_t run = 1;
      while (i + run < n && line[i + run] == '`') ++run;
      size_t j = i + run;
      while (j + run <= n) {
        if (line[j] == '`') {
          size_t k = 0;
          while (j + k < n && line[j + k] == '`') ++k;
          if (k == run) {
            j += k;
            break;
          }
          j += k;
          continue;
        }
        ++j;
      }
      paint(tok, i, j, Syn::Code);
      i = j;
      continue;
    }
    if (line[i] == '|') {
      paint(tok, i, i + 1, Syn::Punct);
      ++i;
      continue;
    }
    if (i + 1 < n && line[i] == '~' && line[i + 1] == '~') {
      size_t end = md_close(line, i, '~', 2);
      if (end) {
        paint(tok, i, end, Syn::Comment);
        i = end;
        continue;
      }
    }
    if (line[i] == '*' || line[i] == '_') {
      char m = line[i];
      size_t run = 1;
      while (i + run < n && line[i + run] == m) ++run;
      size_t use = run > 2 ? 2 : run;
      size_t end = md_close(line, i, m, use);
      if (end) {
        paint(tok, i, i + use, Syn::Punct);
        paint(tok, i + use, end - use, use >= 2 ? Syn::Keyword : Syn::Type);
        paint(tok, end - use, end, Syn::Punct);
        i = end;
        continue;
      }
      paint(tok, i, i + run, Syn::Punct);
      i += run;
      continue;
    }
    if (line[i] == '<') {
      size_t gt = line.find('>', i + 1);
      if (gt != std::string::npos && gt - i < 80) {
        paint(tok, i, gt + 1, Syn::Preproc);
        i = gt + 1;
        continue;
      }
    }
    if (i + 7 < n && line.compare(i, 7, "http://") == 0) {
      size_t j = i + 7;
      while (j < n && !std::isspace(static_cast<unsigned char>(line[j])) && line[j] != ')') ++j;
      paint(tok, i, j, Syn::String);
      i = j;
      continue;
    }
    if (i + 8 < n && line.compare(i, 8, "https://") == 0) {
      size_t j = i + 8;
      while (j < n && !std::isspace(static_cast<unsigned char>(line[j])) && line[j] != ')') ++j;
      paint(tok, i, j, Syn::String);
      i = j;
      continue;
    }
    if (line[i] == '!' || line[i] == '[') {
      size_t a = i;
      if (line[i] == '!') ++i;
      if (i < n && line[i] == '[') {
        size_t rb = line.find(']', i + 1);
        if (rb != std::string::npos && rb + 1 < n && line[rb + 1] == '(') {
          size_t rp = line.find(')', rb + 2);
          if (rp != std::string::npos) {
            paint(tok, a, i + 1, Syn::Punct);
            paint(tok, i + 1, rb, Syn::Ident);
            paint(tok, rb, rb + 2, Syn::Punct);
            paint(tok, rb + 2, rp, Syn::String);
            paint(tok, rp, rp + 1, Syn::Punct);
            i = rp + 1;
            continue;
          }
        }
      }
      i = a + 1;
      continue;
    }
    ++i;
  }
  return kStNorm;
}

}  // namespace

int highlight_line(const std::string& ft, const std::string& line, int state,
                   std::vector<Syn>* tok) {
  int st;
  if (ft == "c" || ft == "cpp" || ft == "objc" || ft == "objcpp")
    st = code_line(line, state, tok, false, ft != "c");
  else if (ft == "rust")
    st = code_line(line, state, tok, true, false);
  else if (ft == "markdown")
    st = md_line(line, state, tok);
  else
    st = common_line(line, state, tok);
  paint_todos(line, tok);
  return st;
}

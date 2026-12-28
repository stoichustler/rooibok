#include "syntax.h"

#include <cctype>
#include <cstring>

Rgb syn_color(Syn s) {
  switch (s) {
    case Syn::Comment:
      return kTheme.gray_dim;
    case Syn::String:
      return {180, 140, 90};
    case Syn::Number:
      return {200, 160, 90};
    case Syn::Keyword:
      return kTheme.accent;
    case Syn::Type:
      return {80, 170, 200};
    case Syn::Punct:
      return kTheme.text_secondary;
    case Syn::Ident:
      return kTheme.text_primary;
    case Syn::Preproc:
      return {140, 110, 180};
    case Syn::Heading:
      return kTheme.accent;
    case Syn::Code:
      return {80, 180, 120};
    case Syn::Text:
    default:
      return kTheme.text_primary;
  }
}

namespace {

constexpr int kStNorm = 0;
constexpr int kStBlock = 1;
constexpr int kStFence = 2;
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

const char* kCKw[] = {
    "alignas",      "alignof",    "and",         "auto",        "bool",         "break",
    "case",         "catch",      "class",       "co_await",    "co_return",    "co_yield",
    "concept",      "const",      "consteval",   "constexpr",   "constinit",    "continue",
    "decltype",     "default",    "delete",      "do",          "else",         "enum",
    "explicit",     "export",     "extern",      "false",       "final",        "for",
    "friend",       "goto",       "if",          "inline",      "mutable",      "namespace",
    "new",          "noexcept",   "not",         "nullptr",     "operator",     "or",
    "override",     "private",    "protected",   "public",      "register",     "requires",
    "restrict",     "return",     "sizeof",      "static",      "static_assert","struct",
    "switch",       "template",   "this",        "thread_local","throw",        "true",
    "try",          "typedef",    "typeid",      "typename",    "union",        "using",
    "virtual",      "volatile",   "while",       "xor",         nullptr};

const char* kCTy[] = {"char",     "char8_t",  "char16_t", "char32_t", "double",   "float",
                      "int",      "int8_t",   "int16_t",  "int32_t",  "int64_t",  "long",
                      "ptrdiff_t","short",    "signed",   "size_t",   "ssize_t",  "uint8_t",
                      "uint16_t", "uint32_t", "uint64_t", "unsigned", "void",     "wchar_t",
                      nullptr};

const char* kRsKw[] = {
    "as",       "async",    "await",    "break",  "const",   "continue", "crate",  "dyn",
    "else",     "enum",     "extern",   "false",  "fn",      "for",      "if",     "impl",
    "in",       "let",      "loop",     "match",  "mod",     "move",     "mut",    "pub",
    "ref",      "return",   "self",     "Self",   "static",  "struct",   "super",  "trait",
    "true",     "type",     "unsafe",   "use",    "where",   "while",    "union",  nullptr};

const char* kRsTy[] = {"Box",  "Option", "Result", "Self", "String", "Vec",  "bool", "char",
                       "f32",  "f64",    "i128",   "i16",  "i32",    "i64",  "i8",   "isize",
                       "str",  "u128",   "u16",    "u32",  "u64",    "u8",   "usize", nullptr};

int code_line(const std::string& line, int state, std::vector<Syn>* tok, bool rust, bool cpp) {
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
    paint(tok, 0, end + 2 < lim ? end + 2 : lim, Syn::Comment);
    i = end + 2;
    state = kStNorm;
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
    if (!rust && i == 0) {
      size_t j = 0;
      while (j < n && std::isspace(static_cast<unsigned char>(line[j]))) ++j;
      if (j < n && line[j] == '#') {
        paint(tok, 0, lim, Syn::Preproc);
        return kStNorm;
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
        else if (has(kRsTy, w, wn)) s = Syn::Type;
        else if (std::isupper(c)) s = Syn::Type;
      } else {
        if (has(kCKw, w, wn)) s = Syn::Keyword;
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

const char* kCommonKw[] = {
    "and",      "as",       "async",    "await",    "break",    "case",     "catch",    "class",
    "const",    "continue", "def",      "default",  "defer",    "do",       "elif",     "else",
    "end",      "enum",     "export",   "extends",  "false",    "finally",  "fn",       "for",
    "from",     "func",     "function", "go",       "if",       "impl",     "import",   "in",
    "interface","is",       "lambda",   "let",      "match",    "mod",      "module",   "new",
    "nil",      "none",     "not",      "null",     "or",       "package",  "pass",     "private",
    "pub",      "public",   "return",   "self",     "static",   "struct",   "switch",   "then",
    "this",     "throw",    "true",     "try",      "type",     "typeof",   "unless",   "until",
    "use",      "var",      "void",     "while",    "with",     "yield",    nullptr};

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
    paint(tok, 0, end + 2 < lim ? end + 2 : lim, Syn::Comment);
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

int md_line(const std::string& line, int state, std::vector<Syn>* tok) {
  const size_t n = line.size();
  size_t lim = n < kMaxTok ? n : kMaxTok;
  if (tok) tok->assign(lim, Syn::Text);
  if (state == kStFence) {
    if (n >= 3 && line.compare(0, 3, "```") == 0) {
      paint(tok, 0, lim, Syn::Punct);
      return kStNorm;
    }
    paint(tok, 0, lim, Syn::Code);
    return kStFence;
  }
  size_t i = 0;
  while (i < n && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
  if (i < n && line[i] == '#') {
    paint(tok, 0, lim, Syn::Heading);
    return kStNorm;
  }
  if (n >= 3 && (line.compare(0, 3, "```") == 0 || line.compare(0, 3, "~~~") == 0)) {
    paint(tok, 0, lim, Syn::Punct);
    return kStFence;
  }
  while (i < n) {
    if (line[i] == '`') {
      size_t j = i + 1;
      while (j < n && line[j] != '`') ++j;
      if (j < n) ++j;
      paint(tok, i, j, Syn::Code);
      i = j;
      continue;
    }
    if ((line[i] == '*' || line[i] == '_' || line[i] == '[' || line[i] == ']' || line[i] == '(' ||
         line[i] == ')') &&
        tok && i < tok->size()) {
      (*tok)[i] = Syn::Punct;
    }
    ++i;
  }
  return kStNorm;
}

}  // namespace

int highlight_line(const std::string& ft, const std::string& line, int state,
                   std::vector<Syn>* tok) {
  if (ft == "c" || ft == "cpp" || ft == "objc" || ft == "objcpp")
    return code_line(line, state, tok, false, ft != "c");
  if (ft == "rust") return code_line(line, state, tok, true, false);
  if (ft == "markdown") return md_line(line, state, tok);
  return common_line(line, state, tok);
}

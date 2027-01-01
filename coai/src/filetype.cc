#include "filetype.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string basename(const std::string& path) {
  auto sl = path.find_last_of("/\\");
  return sl == std::string::npos ? path : path.substr(sl + 1);
}

std::string ext_of(const std::string& name) {
  if (name.empty()) return {};
  if (name[0] == '.') {
    // .bashrc / .gitignore — try after the first dot if there is another.
    auto d = name.find('.', 1);
    if (d != std::string::npos && d + 1 < name.size()) return lower(name.substr(d + 1));
    return lower(name.substr(1));
  }
  auto d = name.rfind('.');
  if (d == std::string::npos || d == 0 || d + 1 >= name.size()) return {};
  return lower(name.substr(d + 1));
}

struct Pair {
  const char* key;
  const char* ft;
};

// Subset of Vim runtime/autoload/dist/ft.vim ft_from_ext / ft_from_name.
const Pair kExt[] = {
    {"adb", "ada"},      {"ads", "ada"},      {"ada", "ada"},
    {"asm", "asm"},      {"s", "asm"},
    {"awk", "awk"},      {"bash", "sh"},      {"sh", "sh"},      {"zsh", "zsh"},
    {"bat", "dosbatch"}, {"cmd", "dosbatch"},
    {"c", "c"},          {"h", "c"},          {"cc", "cpp"},     {"hh", "cpp"},
    {"cpp", "cpp"},      {"cxx", "cpp"},      {"hpp", "cpp"},    {"hxx", "cpp"},
    {"cs", "cs"},        {"css", "css"},      {"scss", "scss"},
    {"cmake", "cmake"},  {"dart", "dart"},    {"diff", "diff"},  {"patch", "diff"},
    {"el", "lisp"},      {"erl", "erlang"},   {"ex", "elixir"},  {"exs", "elixir"},
    {"fs", "fsharp"},    {"f90", "fortran"},  {"f95", "fortran"},
    {"go", "go"},        {"gradle", "groovy"}, {"groovy", "groovy"},
    {"hs", "haskell"},   {"html", "html"},    {"htm", "html"},   {"xhtml", "html"},
    {"svg", "svg"},      {"ppt", "html"},     {"pptx", "html"},
    {"ini", "dosini"},   {"java", "java"},    {"js", "javascript"}, {"mjs", "javascript"},
    {"cjs", "javascript"}, {"json", "json"},  {"jsonc", "jsonc"},
    {"jsx", "javascriptreact"}, {"kt", "kotlin"}, {"kts", "kotlin"},
    {"lua", "lua"},      {"m", "objc"},       {"mm", "objcpp"},
    {"md", "markdown"},  {"markdown", "markdown"}, {"mkd", "markdown"},
    {"mdown", "markdown"}, {"mkdn", "markdown"}, {"mdwn", "markdown"},
    {"ml", "ocaml"},     {"mli", "ocaml"},    {"nim", "nim"},
    {"php", "php"},      {"pl", "perl"},      {"pm", "perl"},
    {"proto", "proto"},  {"py", "python"},    {"pyi", "python"},
    {"r", "r"},          {"rb", "ruby"},      {"rs", "rust"},
    {"scala", "scala"},  {"sql", "sql"},      {"svelte", "svelte"},
    {"swift", "swift"},  {"tex", "tex"},      {"toml", "toml"},
    {"ts", "typescript"}, {"tsx", "typescriptreact"},
    {"vim", "vim"},      {"vue", "vue"},      {"xml", "xml"},    {"yaml", "yaml"},
    {"yml", "yaml"},     {"zig", "zig"},      {"gn", "gn"},      {"gni", "gn"},
    {"make", "make"},    {"mk", "make"},      {"makefile", "make"}, {"mak", "make"},
    {"dockerfile", "dockerfile"}, {"tf", "terraform"},
    {"txt", "text"},     {"log", "log"},
    {nullptr, nullptr},
};

const Pair kName[] = {
    {"makefile", "make"},     {"gnumakefile", "make"}, {"makefile.am", "make"},
    {"makefile.in", "make"},  {"cmakelists.txt", "cmake"},
    {"dockerfile", "dockerfile"}, {"vagrantfile", "ruby"},
    {"gemfile", "ruby"},      {"rakefile", "ruby"},    {"brewfile", "ruby"},
    {"cargo.toml", "toml"},   {"go.mod", "gomod"},     {"go.sum", "gosum"},
    {"package.json", "json"}, {"tsconfig.json", "json"},
    {"commit_editmsg", "gitcommit"}, {".gitignore", "gitignore"},
    {".gitmodules", "gitconfig"}, {".gitconfig", "gitconfig"},
    {".bashrc", "sh"},        {".bash_profile", "sh"}, {".zshrc", "zsh"},
    {".profile", "sh"},       {".vimrc", "vim"},       {"vimrc", "vim"},
    {nullptr, nullptr},
};

const Pair kShebang[] = {
    {"bash", "sh"}, {"sh", "sh"}, {"dash", "sh"}, {"ksh", "sh"}, {"zsh", "zsh"},
    {"python", "python"}, {"python2", "python"}, {"python3", "python"},
    {"perl", "perl"},     {"ruby", "ruby"},      {"node", "javascript"},
    {"nodejs", "javascript"}, {"lua", "lua"},    {"awk", "awk"},
    {"gawk", "awk"},      {"php", "php"},        {"wish", "tcl"},
    {"tclsh", "tcl"},     {"expect", "expect"},  {"make", "make"},
    {nullptr, nullptr},
};

const char* lookup(const Pair* t, const std::string& key) {
  for (; t->key; ++t)
    if (key == t->key) return t->ft;
  return nullptr;
}

std::string shebang_name(const std::string& line) {
  if (line.size() < 2 || line[0] != '#' || line[1] != '!') return {};
  std::string s = line.substr(2);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s[0]))) s.erase(s.begin());
  // env [-S] prog
  auto tok = [&](std::string& in) {
    while (!in.empty() && std::isspace(static_cast<unsigned char>(in[0]))) in.erase(in.begin());
    size_t i = 0;
    while (i < in.size() && !std::isspace(static_cast<unsigned char>(in[i]))) ++i;
    std::string t = in.substr(0, i);
    in = in.substr(i);
    return t;
  };
  std::string first = tok(s);
  auto slash = first.find_last_of("/\\");
  std::string base = slash == std::string::npos ? first : first.substr(slash + 1);
  if (base == "env" || base == "busybox") {
    std::string n = tok(s);
    while (!n.empty() && (n[0] == '-' || n.find('=') != std::string::npos)) n = tok(s);
    base = n;
    slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base = base.substr(slash + 1);
  }
  // python3.12 -> python3
  while (!base.empty() && (std::isdigit(static_cast<unsigned char>(base.back())) || base.back() == '.'))
    base.pop_back();
  return lower(base);
}

}  // namespace

std::string detect_filetype(const std::string& path, const std::vector<std::string>& lines) {
  std::string name = lower(basename(path));
  if (const char* ft = lookup(kName, name)) return ft;
  std::string ext = ext_of(name);
  if (!ext.empty()) {
    if (const char* ft = lookup(kExt, ext)) return ft;
    // foo.cpp.bak / foo.cc.in — strip one backup/generated suffix like Vim.
    static const char* kStrip[] = {"bak", "orig", "old", "new", "in", "dpkg-dist", "rpmsave",
                                   "rpmnew", nullptr};
    for (int i = 0; kStrip[i]; ++i) {
      if (ext == kStrip[i]) {
        auto d = name.rfind('.');
        if (d != std::string::npos) {
          std::string inner = name.substr(0, d);
          std::string e2 = ext_of(inner);
          if (const char* ft = lookup(kExt, e2)) return ft;
        }
      }
    }
  }
  if (!lines.empty()) {
    std::string prog = shebang_name(lines[0]);
    if (const char* ft = lookup(kShebang, prog)) return ft;
  }
  return {};
}

bool is_compressed(const std::string& path) {
  std::string name = lower(basename(path));
  static const char* kExt[] = {"gz",  "tgz", "bz2", "tbz", "tbz2", "xz",  "txz", "lz",  "lzma",
                               "zst", "zstd","lz4", "br",  "zip",  "jar", "war", "ear", "apk",
                               "7z",  "rar", "cab", "deb", "rpm",  "iso", "dmg", "whl", "egg",
                               "sz",  "snappy", nullptr};
  std::string ext = ext_of(name);
  for (int i = 0; kExt[i]; ++i)
    if (ext == kExt[i]) return true;
  if (name.size() > 7 && name.compare(name.size() - 7, 7, ".tar.gz") == 0) return true;
  if (name.size() > 8 && name.compare(name.size() - 8, 8, ".tar.bz2") == 0) return true;
  if (name.size() > 7 && name.compare(name.size() - 7, 7, ".tar.xz") == 0) return true;
  return false;
}

bool is_compressed_bytes(const void* data, size_t n) {
  if (!data || n < 2) return false;
  const unsigned char* p = static_cast<const unsigned char*>(data);
  if (n >= 2 && p[0] == 0x1f && p[1] == 0x8b) return true;              // gzip
  if (n >= 3 && p[0] == 'B' && p[1] == 'Z' && p[2] == 'h') return true;  // bzip2
  if (n >= 6 && p[0] == 0xfd && p[1] == '7' && p[2] == 'z' && p[3] == 'X' && p[4] == 'Z' &&
      p[5] == 0x00)
    return true;  // xz
  if (n >= 4 && p[0] == 0x28 && p[1] == 0xb5 && p[2] == 0x2f && p[3] == 0xfd) return true;  // zstd
  if (n >= 4 && p[0] == 0x04 && p[1] == 0x22 && p[2] == 0x4d && p[3] == 0x18) return true;  // lz4
  if (n >= 4 && p[0] == 'P' && p[1] == 'K' && (p[2] == 0x03 || p[2] == 0x05 || p[2] == 0x07) &&
      (p[3] == 0x04 || p[3] == 0x06 || p[3] == 0x08))
    return true;  // zip
  if (n >= 6 && p[0] == '7' && p[1] == 'z' && p[2] == 0xbc && p[3] == 0xaf && p[4] == 0x27 &&
      p[5] == 0x1c)
    return true;  // 7z
  if (n >= 7 && p[0] == 'R' && p[1] == 'a' && p[2] == 'r' && p[3] == '!') return true;  // rar
  if (n >= 4 && p[0] == 0x1f && p[1] == 0x9d) return true;  // compress .Z
  return false;
}

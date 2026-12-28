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
    {"ini", "dosini"},   {"java", "java"},    {"js", "javascript"}, {"mjs", "javascript"},
    {"cjs", "javascript"}, {"json", "json"},  {"jsonc", "jsonc"},
    {"jsx", "javascriptreact"}, {"kt", "kotlin"}, {"kts", "kotlin"},
    {"lua", "lua"},      {"m", "objc"},       {"mm", "objcpp"},
    {"md", "markdown"},  {"markdown", "markdown"}, {"mkd", "markdown"},
    {"ml", "ocaml"},     {"mli", "ocaml"},    {"nim", "nim"},
    {"php", "php"},      {"pl", "perl"},      {"pm", "perl"},
    {"proto", "proto"},  {"py", "python"},    {"pyi", "python"},
    {"r", "r"},          {"rb", "ruby"},      {"rs", "rust"},
    {"scala", "scala"},  {"sql", "sql"},      {"svelte", "svelte"},
    {"swift", "swift"},  {"tex", "tex"},      {"toml", "toml"},
    {"ts", "typescript"}, {"tsx", "typescriptreact"},
    {"vim", "vim"},      {"vue", "vue"},      {"xml", "xml"},    {"yaml", "yaml"},
    {"yml", "yaml"},     {"zig", "zig"},      {"gn", "gn"},      {"gni", "gn"},
    {"make", "make"},    {"mk", "make"},      {"makefile", "make"},
    {"dockerfile", "dockerfile"}, {"tf", "terraform"},
    {"txt", "text"},     {"log", "log"},
    {nullptr, nullptr},
};

const Pair kName[] = {
    {"makefile", "make"},     {"gnumakefile", "make"}, {"cmakelists.txt", "cmake"},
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

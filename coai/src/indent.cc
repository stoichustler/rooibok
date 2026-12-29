#include "indent.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <numeric>
#include <unistd.h>

namespace {

std::string lower_copy(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(std::string s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

std::string basename_of(const std::string& path) {
  auto sl = path.find_last_of('/');
  return sl == std::string::npos ? path : path.substr(sl + 1);
}

std::string parent_dir(const std::string& path) {
  auto sl = path.find_last_of('/');
  if (sl == std::string::npos) return ".";
  if (sl == 0) return "/";
  return path.substr(0, sl);
}

std::string abs_path(const std::string& path) {
  char buf[4096];
  if (!path.empty() && realpath(path.c_str(), buf)) return buf;
  std::string dir = path.empty() ? "." : parent_dir(path);
  std::string base = path.empty() ? std::string() : basename_of(path);
  if (realpath(dir.c_str(), buf)) {
    std::string d = buf;
    if (base.empty()) return d;
    if (d == "/") return d + base;
    return d + "/" + base;
  }
  if (path.empty()) {
    if (getcwd(buf, sizeof(buf))) return buf;
    return ".";
  }
  if (path[0] == '/') return path;
  if (getcwd(buf, sizeof(buf))) {
    std::string cwd = buf;
    if (cwd == "/") return cwd + path;
    return cwd + "/" + path;
  }
  return path;
}

const char* matching_brace(const char* g) {
  int depth = 0;
  for (const char* p = g; *p; ++p) {
    if (*p == '\\' && p[1]) {
      ++p;
      continue;
    }
    if (*p == '{') ++depth;
    else if (*p == '}') {
      if (--depth == 0) return p;
    }
  }
  return nullptr;
}

bool glob_match(const char* g, const char* s);

bool glob_brace(const char* g, const char* s) {
  const char* end = matching_brace(g);
  if (!end) return *s == '{' && glob_match(g + 1, s + 1);
  const char* rest = end + 1;
  const char* start = g + 1;
  int depth = 0;
  for (const char* p = start; p <= end; ++p) {
    if (p < end && *p == '\\' && p[1]) {
      ++p;
      continue;
    }
    if (p < end && *p == '{') ++depth;
    else if (p < end && *p == '}') --depth;
    if ((p == end || (*p == ',' && depth == 0))) {
      std::string alt(start, p);
      alt.append(rest);
      if (glob_match(alt.c_str(), s)) return true;
      start = p + 1;
    }
  }
  return false;
}

bool glob_class(const char* g, const char* s, const char** g_out) {
  if (!*s) return false;
  const char* p = g + 1;
  bool neg = *p == '!' || *p == '^';
  if (neg) ++p;
  bool ok = false;
  while (*p && *p != ']') {
    if (p[0] == '\\' && p[1]) ++p;
    if (p[1] == '-' && p[2] && p[2] != ']') {
      unsigned char a = static_cast<unsigned char>(*p);
      unsigned char b = static_cast<unsigned char>(p[2]);
      unsigned char c = static_cast<unsigned char>(*s);
      if (c >= a && c <= b) ok = true;
      p += 3;
      continue;
    }
    if (*p == *s) ok = true;
    ++p;
  }
  if (*p != ']') return *s == '[' && glob_match(g + 1, s + 1);
  *g_out = p + 1;
  if (neg) ok = !ok;
  return ok && glob_match(*g_out, s + 1);
}

bool glob_match(const char* g, const char* s) {
  while (*g) {
    if (*g == '\\' && g[1]) {
      if (*s != g[1]) return false;
      g += 2;
      ++s;
      continue;
    }
    if (*g == '*') {
      if (g[1] == '*') {
        const char* g2 = g + 2;
        while (*g2 == '*') ++g2;
        if (*g2 == '/') ++g2;
        do {
          if (glob_match(g2, s)) return true;
        } while (*s++);
        return false;
      }
      const char* g2 = g + 1;
      do {
        if (glob_match(g2, s)) return true;
        if (*s == 0 || *s == '/') break;
        ++s;
      } while (true);
      return false;
    }
    if (*g == '?') {
      if (*s == 0 || *s == '/') return false;
      ++g;
      ++s;
      continue;
    }
    if (*g == '{') return glob_brace(g, s);
    if (*g == '[') {
      const char* next = nullptr;
      return glob_class(g, s, &next);
    }
    if (*s != *g) return false;
    ++g;
    ++s;
  }
  return *s == 0;
}

bool section_match(const std::string& glob, const std::string& rel, const std::string& base) {
  if (glob.find('/') == std::string::npos) return glob_match(glob.c_str(), base.c_str());
  std::string g = glob;
  if (!g.empty() && g[0] == '/') g.erase(g.begin());
  return glob_match(g.c_str(), rel.c_str());
}

using OptMap = std::map<std::string, std::string>;

bool parse_editorconfig(const std::string& conf, const std::string& target, OptMap* opts,
                        bool* root) {
  std::ifstream in(conf);
  if (!in) return false;
  std::string conf_dir = parent_dir(conf);
  std::string rel = target;
  if (rel.size() > conf_dir.size() && rel.compare(0, conf_dir.size(), conf_dir) == 0 &&
      (rel.size() == conf_dir.size() || rel[conf_dir.size()] == '/')) {
    rel = rel.substr(conf_dir.size());
    if (!rel.empty() && rel[0] == '/') rel.erase(rel.begin());
  }
  std::string base = basename_of(target);
  bool in_section = false;
  bool matching = false;
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xef) {
      if (static_cast<unsigned char>(line[1]) == 0xbb &&
          static_cast<unsigned char>(line[2]) == 0xbf)
        line.erase(0, 3);
    }
    std::string t = trim(line);
    if (t.empty() || t[0] == '#' || t[0] == ';') continue;
    if (t[0] == '[') {
      auto rb = t.find(']');
      if (rb == std::string::npos) continue;
      in_section = true;
      matching = section_match(t.substr(1, rb - 1), rel, base);
      continue;
    }
    auto sep = t.find_first_of("=:");
    if (sep == std::string::npos) continue;
    std::string key = lower_copy(trim(t.substr(0, sep)));
    std::string val = trim(t.substr(sep + 1));
    if (val.size() >= 2 && val.front() == '"' && val.back() == '"')
      val = val.substr(1, val.size() - 2);
    if (key.empty()) continue;
    if (!in_section && key == "root") {
      *root = lower_copy(val) == "true";
      continue;
    }
    if (matching) (*opts)[key] = val;
  }
  return true;
}

void apply_editorconfig(const std::string& path, IndentStyle* st) {
  if (path.empty()) return;
  std::string target = abs_path(path);
  std::string dir = parent_dir(target);
  OptMap acc;
  for (;;) {
    std::string conf = (dir == "/" ? std::string("/.editorconfig") : dir + "/.editorconfig");
    OptMap got;
    bool root = false;
    if (parse_editorconfig(conf, target, &got, &root)) {
      for (auto& kv : acc) got[kv.first] = kv.second;
      acc.swap(got);
      if (root) break;
    }
    if (dir == "/" || dir.empty()) break;
    std::string up = parent_dir(dir);
    if (up == dir) break;
    dir = up;
  }
  auto get = [&](const char* k) -> const std::string* {
    auto it = acc.find(k);
    if (it == acc.end()) return nullptr;
    if (lower_copy(it->second) == "unset") return nullptr;
    return &it->second;
  };
  const std::string* style = get("indent_style");
  const std::string* size = get("indent_size");
  const std::string* tw = get("tab_width");
  if (style) {
    std::string s = lower_copy(*style);
    if (s == "tab") st->expand = false;
    else if (s == "space") st->expand = true;
  }
  int indent_size = 0;
  if (size) {
    std::string s = lower_copy(*size);
    if (s != "tab") indent_size = std::atoi(s.c_str());
  }
  int tab_width = tw ? std::atoi(tw->c_str()) : 0;
  if (indent_size > 0 && tab_width <= 0) tab_width = indent_size;
  if (size && lower_copy(*size) == "tab" && tab_width > 0) indent_size = tab_width;
  if (tab_width > 0) st->tabstop = tab_width;
  if (indent_size > 0) st->shiftwidth = indent_size;
  else if (!st->expand) {
    if (st->tabstop < 1 || (style && lower_copy(*style) == "tab" && !tw && !size))
      st->tabstop = 8;
    st->shiftwidth = st->tabstop;
  }
}

bool is_modeline_prefix(const std::string& s, size_t i) {
  if (i > 0) {
    unsigned char p = static_cast<unsigned char>(s[i - 1]);
    if (!std::isspace(p) && p != ':' && p != '/' && p != '*' && p != '#' && p != '-' && p != '"')
      return false;
  }
  if (s.compare(i, 4, "vim:") == 0 || s.compare(i, 4, "Vim:") == 0) return true;
  if (s.compare(i, 3, "vi:") == 0) return true;
  if (s.compare(i, 3, "ex:") == 0 && i > 0) return true;
  return false;
}

void apply_modeline_token(std::string tok, IndentStyle* st) {
  tok = trim(tok);
  if (tok.empty()) return;
  bool no = tok.size() > 2 && tok.compare(0, 2, "no") == 0;
  std::string name = no ? tok.substr(2) : tok;
  auto eq = name.find('=');
  std::string val;
  if (eq != std::string::npos) {
    val = name.substr(eq + 1);
    name = name.substr(0, eq);
  }
  name = lower_copy(name);
  if (name == "et" || name == "expandtab") {
    st->expand = !no;
    return;
  }
  int n = val.empty() ? 0 : std::atoi(val.c_str());
  if (n <= 0) return;
  if (name == "ts" || name == "tabstop") st->tabstop = n;
  else if (name == "sw" || name == "shiftwidth") st->shiftwidth = n;
  else if (name == "sts" || name == "softtabstop") {
    if (st->expand) st->shiftwidth = n;
  }
}

void apply_modeline_line(const std::string& line, IndentStyle* st) {
  size_t i = 0;
  while (i < line.size()) {
    if (is_modeline_prefix(line, i)) break;
    ++i;
  }
  if (i >= line.size()) return;
  while (i < line.size() && line[i] != ':') ++i;
  if (i >= line.size()) return;
  ++i;
  std::string rest = trim(line.substr(i));
  if (rest.compare(0, 4, "set ") == 0) rest = rest.substr(4);
  else if (rest.compare(0, 3, "se ") == 0) rest = rest.substr(3);
  auto colon = rest.find(':');
  if (colon != std::string::npos) rest = rest.substr(0, colon);
  std::string tok;
  for (char c : rest) {
    if (std::isspace(static_cast<unsigned char>(c))) {
      apply_modeline_token(tok, st);
      tok.clear();
    } else {
      tok += c;
    }
  }
  apply_modeline_token(tok, st);
}

void apply_modelines(const std::vector<std::string>& lines, IndentStyle* st) {
  constexpr int kN = 5;
  int n = static_cast<int>(lines.size());
  for (int i = 0; i < n && i < kN; ++i) apply_modeline_line(lines[static_cast<size_t>(i)], st);
  for (int i = 0; i < kN && n - 1 - i >= kN; ++i)
    apply_modeline_line(lines[static_cast<size_t>(n - 1 - i)], st);
}

bool apply_content(const std::vector<std::string>& lines, IndentStyle* st) {
  int tabs = 0, spaces = 0;
  int vote[9] = {};
  int prev = -1;
  int gcd = 0;
  size_t n = lines.size() < 1024 ? lines.size() : 1024;
  for (size_t i = 0; i < n; ++i) {
    const std::string& ln = lines[i];
    if (ln.empty()) continue;
    if (ln[0] == '\t') {
      ++tabs;
      prev = -1;
      continue;
    }
    if (ln[0] != ' ') continue;
    size_t j = 0;
    while (j < ln.size() && ln[j] == ' ') ++j;
    if (j < ln.size() && ln[j] == '\t') continue;
    if (j == ln.size()) continue;
    ++spaces;
    int w = static_cast<int>(j);
    gcd = gcd == 0 ? w : std::gcd(gcd, w);
    if (prev >= 0 && w != prev) {
      int d = w > prev ? w - prev : prev - w;
      if (d >= 2 && d <= 8) ++vote[d];
    }
    prev = w;
  }
  if (tabs == 0 && spaces == 0) return false;
  if (tabs > spaces) {
    st->expand = false;
    st->tabstop = 8;
    st->shiftwidth = 8;
    return true;
  }
  int best = 0, bestv = 0;
  const int cand[] = {2, 4, 8, 3};
  for (int d : cand) {
    if (vote[d] > bestv) {
      bestv = vote[d];
      best = d;
    }
  }
  if (best == 0 && gcd >= 2 && gcd <= 8) best = gcd;
  if (best == 0) return false;
  st->expand = true;
  st->shiftwidth = best;
  st->tabstop = best;
  return true;
}

}  // namespace

IndentStyle detect_indent(const std::string& path, const std::vector<std::string>& lines,
                          const std::string& ft) {
  (void)ft;
  IndentStyle st;
  bool from_file = apply_content(lines, &st);
  apply_modelines(lines, &st);
  if (!from_file) apply_editorconfig(path, &st);
  if (st.tabstop < 1) st.tabstop = 8;
  if (st.shiftwidth < 1) st.shiftwidth = st.expand ? 2 : st.tabstop;
  return st;
}

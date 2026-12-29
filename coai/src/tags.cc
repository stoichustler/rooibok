#include "tags.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <unistd.h>
#include <sys/stat.h>

namespace {

std::string join(const std::string& a, const std::string& b) {
  if (a.empty() || a == ".") return b;
  if (a.back() == '/') return a + b;
  return a + "/" + b;
}

std::string parent(const std::string& p) {
  auto sl = p.find_last_of('/');
  if (sl == std::string::npos || sl == 0) return sl == 0 ? "/" : std::string();
  return p.substr(0, sl);
}

bool is_file(const std::string& p) {
  struct stat st {};
  return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string unescape_pattern(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      o += s[i + 1];
      ++i;
      continue;
    }
    o += s[i];
  }
  return o;
}

}  // namespace

std::string Tags::find_tags() {
  char cwd[4096];
  std::string dir;
  if (getcwd(cwd, sizeof(cwd))) dir = cwd;
  for (int i = 0; i < 16 && !dir.empty(); ++i) {
    std::string a = join(dir, "tags");
    if (is_file(a)) return a;
    std::string b = join(dir, "TAGS");
    if (is_file(b)) return b;
    std::string next = parent(dir);
    if (next == dir) break;
    dir = next;
  }
  return {};
}

bool Tags::parse(const std::string& path) {
  std::ifstream in(path);
  if (!in) {
    err_ = "cannot read tags";
    return false;
  }
  std::string dir = parent(path);
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '!') continue;
    auto t1 = line.find('\t');
    if (t1 == std::string::npos) continue;
    auto t2 = line.find('\t', t1 + 1);
    if (t2 == std::string::npos) continue;
    TagHit h;
    h.name = line.substr(0, t1);
    std::string f = line.substr(t1 + 1, t2 - t1 - 1);
    if (!f.empty() && f[0] != '/') f = join(dir, f);
    h.path = f;
    std::string addr = line.substr(t2 + 1);
    auto semi = addr.find(";\"");
    if (semi != std::string::npos) addr.resize(semi);
    while (!addr.empty() && (addr.back() == ';' || addr.back() == ' ' || addr.back() == '\r'))
      addr.pop_back();
    if (!addr.empty() && std::isdigit(static_cast<unsigned char>(addr[0]))) {
      h.line = 0;
      for (char c : addr) {
        if (c < '0' || c > '9') break;
        h.line = h.line * 10 + (c - '0');
      }
    } else if (addr.size() >= 2 && (addr[0] == '/' || addr[0] == '?')) {
      char delim = addr[0];
      size_t end = addr.size() - 1;
      if (addr[end] == delim) addr.resize(end);
      addr.erase(addr.begin());
      if (!addr.empty() && addr[0] == '^') addr.erase(addr.begin());
      if (!addr.empty() && addr.back() == '$') addr.pop_back();
      h.pattern = unescape_pattern(addr);
    }
    if (!h.name.empty()) hits_.push_back(std::move(h));
  }
  file_ = path;
  return true;
}

bool Tags::load() {
  hits_.clear();
  file_.clear();
  err_.clear();
  std::string p = find_tags();
  if (p.empty()) {
    err_ = "no tags file";
    return false;
  }
  return parse(p);
}

void Tags::clear() {
  hits_.clear();
  file_.clear();
  err_.clear();
}

std::vector<TagHit> Tags::find(const std::string& name) const {
  std::vector<TagHit> out;
  if (name.empty()) return out;
  for (const auto& h : hits_) {
    if (h.name == name) out.push_back(h);
  }
  return out;
}

std::vector<TagHit> Tags::in_file(const std::string& path) const {
  std::vector<TagHit> out;
  if (path.empty()) return out;
  auto base = [](const std::string& p) {
    auto sl = p.find_last_of('/');
    return sl == std::string::npos ? p : p.substr(sl + 1);
  };
  std::string want = base(path);
  for (const auto& h : hits_) {
    if (h.path == path || base(h.path) == want) out.push_back(h);
  }
  return out;
}

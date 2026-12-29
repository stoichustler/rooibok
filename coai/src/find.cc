#include "find.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr int kMaxFiles = 2000;
constexpr int kMaxDepth = 12;
constexpr int kMaxFileHits = 40;
constexpr int kMaxWordHits = 80;
constexpr long kMaxRead = 256 * 1024;

std::string join(const std::string& a, const std::string& b) {
  if (a.empty() || a == ".") return b;
  if (a.back() == '/') return a + b;
  return a + "/" + b;
}

std::string rel_path(const std::string& root, const std::string& path) {
  if (path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
      path[root.size()] == '/') {
    return path.substr(root.size() + 1);
  }
  if (path == root) return ".";
  return path;
}

std::string lower(const std::string& s) {
  std::string o = s;
  for (char& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return o;
}

}  // namespace

bool Finder::skip_dir(const std::string& name) {
  return name == ".git" || name == ".hg" || name == ".svn" || name == "node_modules" ||
         name == "target" || name == "build" || name == "out" || name == "dist" ||
         name == "__pycache__" || name == ".cache" || name == ".grok" || name == ".agents";
}

int Finder::fuzzy(const std::string& hay, const std::string& needle) {
  if (needle.empty()) return 1;
  std::string h = lower(hay);
  std::string n = lower(needle);
  size_t hi = 0;
  int score = 0;
  int consecutive = 0;
  for (char c : n) {
    bool found = false;
    while (hi < h.size()) {
      if (h[hi] == c) {
        score += 1 + consecutive * 2;
        if (hi == 0 || h[hi - 1] == '/' || h[hi - 1] == '_' || h[hi - 1] == '-') score += 4;
        consecutive += 1;
        found = true;
        ++hi;
        break;
      }
      consecutive = 0;
      ++hi;
    }
    if (!found) return 0;
  }
  score += 32 - std::min(32, static_cast<int>(h.size() / 4));
  return score;
}

void Finder::walk(const std::string& dir, int depth) {
  if (depth > kMaxDepth || static_cast<int>(files_.size()) >= kMaxFiles) return;
  DIR* d = opendir(dir.c_str());
  if (!d) return;
  std::vector<std::string> sub;
  while (dirent* e = readdir(d)) {
    if (e->d_name[0] == '.' && (e->d_name[1] == 0 || (e->d_name[1] == '.' && e->d_name[2] == 0)))
      continue;
    std::string name = e->d_name;
    std::string path = join(dir, name);
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      if (!skip_dir(name)) sub.push_back(path);
    } else if (S_ISREG(st.st_mode)) {
      files_.push_back(path);
      if (static_cast<int>(files_.size()) >= kMaxFiles) break;
    }
  }
  closedir(d);
  std::sort(sub.begin(), sub.end());
  for (const auto& p : sub) {
    if (static_cast<int>(files_.size()) >= kMaxFiles) break;
    walk(p, depth + 1);
  }
}

void Finder::collect(const std::string& root) {
  root_ = root;
  if (root_.empty()) {
    char cwd[4096];
    root_ = getcwd(cwd, sizeof(cwd)) ? cwd : ".";
  }
  files_.clear();
  walk(root_, 0);
}

void Finder::open(const std::string& root, Mode mode) {
  mode_ = mode;
  root_ = root;
  if (root_.empty()) {
    char cwd[4096];
    root_ = getcwd(cwd, sizeof(cwd)) ? cwd : ".";
  }
  files_.clear();
  buf_lines_.clear();
  buf_path_.clear();
  walk(root_, 0);
  std::sort(files_.begin(), files_.end());
  query_.clear();
  search();
}

void Finder::open_buffer(const std::string& path, const std::vector<std::string>& lines) {
  mode_ = Mode::Buffer;
  buf_path_ = path;
  buf_lines_ = lines;
  files_.clear();
  query_.clear();
  search();
}

void Finder::open_tags(const std::string& query, std::vector<FindHit> hits) {
  open_hits(Mode::Tags, std::move(hits));
  query_ = query;
}

void Finder::open_hits(Mode mode, std::vector<FindHit> hits) {
  mode_ = mode;
  query_.clear();
  files_.clear();
  buf_lines_.clear();
  buf_path_.clear();
  hits_ = std::move(hits);
}

void Finder::set_query(const std::string& q) {
  if (q == query_) return;
  query_ = q;
  search();
}

void Finder::search() {
  if (mode_ == Mode::Tags || mode_ == Mode::Bufs || mode_ == Mode::Outline ||
      mode_ == Mode::Complete)
    return;
  hits_.clear();
  struct Ranked {
    int score;
    FindHit hit;
  };

  if (mode_ == Mode::Files) {
    std::vector<Ranked> files;
    std::string q = lower(query_);
    for (const auto& path : files_) {
      std::string rel = rel_path(root_, path);
      int s = 1;
      if (!q.empty()) {
        std::string rel_l = lower(rel);
        auto sl = rel_l.find_last_of('/');
        std::string base = sl == std::string::npos ? rel_l : rel_l.substr(sl + 1);
        if (base == q)
          s = 10000;
        else if (rel_l.size() >= q.size() + 1 && rel_l.compare(rel_l.size() - q.size() - 1, q.size() + 1, "/" + q) == 0)
          s = 9000;
        else if (base.size() >= q.size() && base.compare(0, q.size(), q) == 0)
          s = 8000 + static_cast<int>(q.size());
        else if (base.find(q) != std::string::npos)
          s = 7000;
        else if (rel_l.find(q) != std::string::npos)
          s = 6000;
        else
          s = fuzzy(rel, query_);
        if (s <= 0) continue;
      }
      FindHit h;
      h.kind = FindHit::File;
      h.path = path;
      h.label = rel;
      files.push_back({s, h});
    }
    std::sort(files.begin(), files.end(), [](const Ranked& a, const Ranked& b) {
      if (a.score != b.score) return a.score > b.score;
      return a.hit.label.size() < b.hit.label.size();
    });
    if (files.size() > static_cast<size_t>(kMaxFileHits)) files.resize(kMaxFileHits);
    for (auto& r : files) hits_.push_back(r.hit);
    return;
  }

  if (mode_ == Mode::Buffer) {
    if (query_.empty()) return;
    std::string name = buf_path_;
    auto sl = name.find_last_of('/');
    if (sl != std::string::npos) name = name.substr(sl + 1);
    if (name.empty()) name = "[buffer]";
    int nd = 1;
    for (size_t nlines = buf_lines_.size(); nlines >= 10; nlines /= 10) ++nd;
    for (size_t i = 0; i < buf_lines_.size(); ++i) {
      const std::string& line = buf_lines_[i];
      size_t at = line.find(query_);
      if (at == std::string::npos) continue;
      FindHit h;
      h.kind = FindHit::Word;
      h.path = buf_path_;
      h.line = static_cast<int>(i + 1);
      h.col = static_cast<int>(at);
      h.len = static_cast<int>(query_.size());
      std::string text = line;
      while (!text.empty() && (text[0] == ' ' || text[0] == '\t')) text.erase(text.begin());
      char num[16];
      std::snprintf(num, sizeof(num), "%*d", nd, h.line);
      h.label = std::string(num) + "  " + text;
      h.preview = line;
      hits_.push_back(h);
      if (hits_.size() >= static_cast<size_t>(kMaxWordHits)) return;
    }
    return;
  }

  if (query_.empty()) return;
  std::vector<Ranked> words;
  for (const auto& path : files_) {
    if (static_cast<int>(words.size()) >= kMaxWordHits) break;
    struct stat st {};
    if (stat(path.c_str(), &st) != 0 || st.st_size > kMaxRead) continue;
    std::ifstream in(path);
    if (!in) continue;
    std::string line;
    int lineno = 0;
    std::string rel = rel_path(root_, path);
    while (std::getline(in, line)) {
      ++lineno;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      size_t at = line.find(query_);
      if (at == std::string::npos) continue;
      FindHit h;
      h.kind = FindHit::Word;
      h.path = path;
      h.line = lineno;
      h.col = static_cast<int>(at);
      h.len = static_cast<int>(query_.size());
      h.label = rel + ":" + std::to_string(lineno);
      h.preview = line;
      if (h.preview.size() > 80) h.preview.resize(80);
      words.push_back({1000 - lineno, h});
      if (static_cast<int>(words.size()) >= kMaxWordHits) break;
    }
  }
  for (auto& r : words) hits_.push_back(r.hit);
}

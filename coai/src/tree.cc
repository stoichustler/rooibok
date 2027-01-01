#include "tree.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <vector>

namespace {

bool is_dir_path(const std::string& p) {
  struct stat st {};
  if (stat(p.c_str(), &st) != 0) return false;
  return S_ISDIR(st.st_mode);
}

std::string join(const std::string& a, const std::string& b) {
  if (a.empty() || a == ".") return b;
  if (a.back() == '/') return a + b;
  return a + "/" + b;
}

void stamp_node(TreeNode* n) {
  struct stat st {};
  if (stat(n->path.c_str(), &st) != 0) {
    n->mtime_sec = 0;
    n->mtime_nsec = 0;
    return;
  }
  n->mtime_sec = static_cast<int64_t>(st.st_mtim.tv_sec);
  n->mtime_nsec = static_cast<int64_t>(st.st_mtim.tv_nsec);
}

bool dir_changed(const TreeNode* n) {
  struct stat st {};
  if (stat(n->path.c_str(), &st) != 0) return true;
  return static_cast<int64_t>(st.st_mtim.tv_sec) != n->mtime_sec ||
         static_cast<int64_t>(st.st_mtim.tv_nsec) != n->mtime_nsec;
}

}  // namespace

void Tree::load_kids(TreeNode* n) {
  n->kids.clear();
  stamp_node(n);
  DIR* d = opendir(n->path.c_str());
  if (!d) return;
  std::vector<TreeNode> dirs, files;
  while (dirent* e = readdir(d)) {
    if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) continue;
    TreeNode c;
    c.name = e->d_name;
    c.path = join(n->path, c.name);
    c.is_dir = is_dir_path(c.path);
    (c.is_dir ? dirs : files).push_back(std::move(c));
  }
  closedir(d);
  auto by_name = [](const TreeNode& a, const TreeNode& b) { return a.name < b.name; };
  std::sort(dirs.begin(), dirs.end(), by_name);
  std::sort(files.begin(), files.end(), by_name);
  n->kids.reserve(dirs.size() + files.size());
  for (auto& x : dirs) n->kids.push_back(std::move(x));
  for (auto& x : files) n->kids.push_back(std::move(x));
}

void Tree::open_cwd() {
  char cwd[4096];
  if (!getcwd(cwd, sizeof(cwd))) {
    root_ = ".";
  } else {
    root_ = cwd;
  }
  root_node_.name = root_;
  root_node_.path = root_;
  root_node_.is_dir = true;
  root_node_.expanded = true;
  load_kids(&root_node_);
  flatten();
}

void Tree::walk(const TreeNode* n, int depth, unsigned last_mask) {
  const size_t nk = n->kids.size();
  for (size_t i = 0; i < nk; ++i) {
    const TreeNode& c = n->kids[i];
    bool last = i + 1 == nk;
    unsigned mask = last_mask;
    if (last && depth < 32) mask |= (1u << depth);
    rows_.push_back({&c, depth, mask});
    if (c.is_dir && c.expanded) walk(&c, depth + 1, mask);
  }
}

void Tree::flatten() {
  rows_.clear();
  walk(&root_node_, 0, 0);
}

void Tree::toggle(size_t i) {
  if (i >= rows_.size()) return;
  TreeNode* n = const_cast<TreeNode*>(rows_[i].node);
  if (!n->is_dir) return;
  n->expanded = !n->expanded;
  if (n->expanded && n->kids.empty()) load_kids(n);
  flatten();
}

int Tree::collapse(size_t i) {
  if (i >= rows_.size()) return -1;
  const TreeRow& r = rows_[i];
  const TreeNode* n = r.node;
  if (n->is_dir && n->expanded) {
    toggle(i);
    return index_of(n->path);
  }
  if (r.depth <= 0) return static_cast<int>(i);
  int parent = -1;
  for (int j = static_cast<int>(i) - 1; j >= 0; --j) {
    if (rows_[static_cast<size_t>(j)].depth < r.depth) {
      parent = j;
      break;
    }
  }
  if (parent < 0) return static_cast<int>(i);
  std::string path = rows_[static_cast<size_t>(parent)].node->path;
  toggle(static_cast<size_t>(parent));
  return index_of(path);
}

TreeNode* Tree::find_node(TreeNode* n, const std::string& path) {
  if (!n) return nullptr;
  if (n->path == path) return n;
  for (auto& c : n->kids) {
    if (TreeNode* f = find_node(&c, path)) return f;
  }
  return nullptr;
}

void Tree::reload_dir(const std::string& dir) {
  TreeNode* n = find_node(&root_node_, dir);
  if (!n || !n->is_dir) return;
  n->expanded = true;
  load_kids(n);
  flatten();
}

void Tree::refresh_node(TreeNode* n) {
  if (!n || !n->is_dir) return;
  if (n->expanded && dir_changed(n)) {
    std::vector<std::string> open;
    for (auto& c : n->kids) {
      if (c.is_dir && c.expanded) open.push_back(c.path);
    }
    load_kids(n);
    for (auto& c : n->kids) {
      if (!c.is_dir) continue;
      for (const auto& p : open) {
        if (c.path == p) {
          c.expanded = true;
          break;
        }
      }
    }
  }
  for (auto& c : n->kids) {
    if (c.is_dir && c.expanded) refresh_node(&c);
  }
}

void Tree::refresh() {
  if (root_.empty()) return;
  refresh_node(&root_node_);
  flatten();
}

int Tree::index_of(const std::string& path) const {
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (rows_[i].node->path == path) return static_cast<int>(i);
  }
  return -1;
}

int Tree::reveal(const std::string& path) {
  if (path.empty() || root_.empty()) return -1;
  if (path.size() < root_.size() || path.compare(0, root_.size(), root_) != 0) return -1;
  if (path.size() > root_.size() && path[root_.size()] != '/') return -1;
  std::string rest = path.size() == root_.size() ? std::string() : path.substr(root_.size() + 1);
  TreeNode* n = &root_node_;
  size_t i = 0;
  while (i < rest.size()) {
    size_t sl = rest.find('/', i);
    std::string part = rest.substr(i, sl == std::string::npos ? std::string::npos : sl - i);
    if (part.empty()) break;
    if (!n->expanded || n->kids.empty()) {
      n->expanded = true;
      load_kids(n);
    }
    TreeNode* next = nullptr;
    for (auto& c : n->kids) {
      if (c.name == part) {
        next = &c;
        break;
      }
    }
    if (!next) break;
    n = next;
    if (sl == std::string::npos) break;
    i = sl + 1;
  }
  flatten();
  return index_of(path);
}

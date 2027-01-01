#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct TreeNode {
  std::string name;
  std::string path;
  bool is_dir = false;
  bool expanded = false;
  int64_t mtime_sec = 0;
  int64_t mtime_nsec = 0;
  std::vector<TreeNode> kids;
};

struct TreeRow {
  const TreeNode* node;
  int depth;
  unsigned last_mask = 0;  // bit d set => last child at that depth
};

class Tree {
 public:
  void open_cwd();
  void flatten();
  void toggle(size_t i);
  int collapse(size_t i);
  void reload_dir(const std::string& dir);
  void refresh();
  int index_of(const std::string& path) const;
  int reveal(const std::string& path);
  bool empty() const { return rows_.empty(); }
  size_t size() const { return rows_.size(); }
  const TreeRow& row(size_t i) const { return rows_[i]; }
  const std::string& root() const { return root_; }

 private:
  void load_kids(TreeNode* n);
  void walk(const TreeNode* n, int depth, unsigned last_mask);
  TreeNode* find_node(TreeNode* n, const std::string& path);
  void refresh_node(TreeNode* n);

  std::string root_;
  TreeNode root_node_;
  std::vector<TreeRow> rows_;
};

#pragma once

#include "indent.h"
#include "syntax.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class Buffer {
 public:
  Buffer();

  bool load(const std::string& path, bool hex = false);
  bool save();
  bool save_as(const std::string& path);

  const std::string& path() const { return path_; }
  const std::string& filetype() const { return ft_; }
  const IndentStyle& indent() const { return indent_; }
  void set_indent(IndentStyle s) { indent_ = s; }
  bool dirty() const { return dirty_; }
  bool binary() const { return binary_; }
  uint64_t rev() const { return rev_; }
  size_t nlines() const { return lines_.size(); }
  const std::string& line(size_t i) const { return lines_[i]; }
  const std::vector<std::string>& lines() const { return lines_; }
  Syn syn_at(size_t row, size_t col) const;

  void insert(size_t row, size_t col, char32_t ch);
  void insert_str(size_t row, size_t col, const std::string& s);
  void erase(size_t row, size_t col);  // delete char at col
  void backspace(size_t* row, size_t* col);
  void split(size_t row, size_t col);  // enter
  void join(size_t row);               // join row with row+1
  void erase_lines(size_t from, size_t n);
  void insert_line(size_t row, std::string s);

  void new_file(const std::string& path);
  void set_path(const std::string& path);
  void set_line(size_t i, std::string s);
  void replace_all(std::vector<std::string> lines, bool dirty);
  bool disk_changed() const;

 private:
  void detect();
  void ensure_state() const;
  void capture_disk();

  std::string path_;
  std::string ft_;
  IndentStyle indent_;
  std::vector<std::string> lines_;
  bool dirty_ = false;
  bool binary_ = false;
  uint64_t rev_ = 0;
  int64_t disk_sec_ = 0;
  int64_t disk_nsec_ = 0;
  int64_t disk_size_ = -1;
  bool disk_ok_ = false;
  bool syn_on_ = false;
  mutable std::vector<int> syn_state_;  // start-of-line state, size nlines+1
  mutable std::vector<Syn> syn_tok_;
  mutable size_t syn_row_ = static_cast<size_t>(-1);
};

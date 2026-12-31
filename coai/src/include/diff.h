#pragma once

#include <string>
#include <time.h>
#include <vector>

struct DiffFile {
  std::string path;   // repo-relative
  char status = 'M';  // M A D R C ?
};

struct DiffHl {
  size_t a = 0;
  size_t b = 0;  // [a, b) bytes
};

struct DiffRow {
  enum Kind { Same, Del, Add, Gap };
  Kind left_kind = Gap;
  Kind right_kind = Gap;
  int left_no = 0;   // 1-based; 0 = empty
  int right_no = 0;
  std::string left;
  std::string right;
  std::vector<DiffHl> left_hl;
  std::vector<DiffHl> right_hl;
};

class DiffView {
 public:
  bool open();
  void close();
  bool empty() const { return files_.empty(); }
  const std::string& error() const { return err_; }
  size_t size() const { return files_.size(); }
  const DiffFile& file(size_t i) const { return files_[i]; }
  std::string disk_path(size_t i) const;
  const std::vector<std::string>& commits() const { return commits_; }
  const std::vector<DiffRow>& rows() const { return rows_; }
  int first_change() const;
  size_t sel() const { return sel_; }
  void select(size_t i);
  const std::string& path() const { return path_; }
  void load_path(const std::string& path, const std::vector<std::string>& buf_lines);
  // Per-line git mark for the current buffer: ' ' same, '+' add, '~' change, '-' deleted-above.
  std::vector<char> line_marks(const std::string& path, const std::vector<std::string>& lines);
  // Cached abbrev-ref HEAD. Empty if not a git repo.
  std::string branch();

 private:
  void collect();
  void collect_log();
  void load(size_t i, const std::string& cur_path, const std::vector<std::string>& buf_lines);

  std::vector<DiffFile> files_;
  std::vector<std::string> commits_;
  std::vector<DiffRow> rows_;
  size_t sel_ = 0;
  std::string path_;
  std::string err_;
  std::string branch_;
  timespec branch_ts_{};
};

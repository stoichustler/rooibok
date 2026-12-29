#pragma once

#include <string>
#include <vector>

struct FindHit {
  enum Kind { File, Word };
  Kind kind = File;
  std::string path;
  std::string label;  // shown: relative path, or path:line
  std::string preview;
  int line = 0;  // 1-based; 0 for file rows
  int col = 0;   // byte offset on that line
  int len = 0;   // match length in bytes; 0 = whole line
};

class Finder {
 public:
  enum class Mode { Files, Words, Buffer, Tags, Bufs, Outline, Complete };

  void open(const std::string& root, Mode mode);
  void open_buffer(const std::string& path, const std::vector<std::string>& lines);
  void open_tags(const std::string& query, std::vector<FindHit> hits);
  void open_hits(Mode mode, std::vector<FindHit> hits);
  void set_query(const std::string& q);
  Mode mode() const { return mode_; }
  const std::string& query() const { return query_; }
  const std::string& root() const { return root_; }
  size_t size() const { return hits_.size(); }
  const FindHit& hit(size_t i) const { return hits_[i]; }
  bool empty() const { return hits_.empty(); }
  const std::vector<std::string>& files() const { return files_; }
  void collect(const std::string& root);

 private:
  void walk(const std::string& dir, int depth);
  void search();
  static bool skip_dir(const std::string& name);
  static int fuzzy(const std::string& hay, const std::string& needle);

  Mode mode_ = Mode::Files;
  std::string root_;
  std::string query_;
  std::vector<std::string> files_;
  std::vector<std::string> buf_lines_;
  std::string buf_path_;
  std::vector<FindHit> hits_;
};

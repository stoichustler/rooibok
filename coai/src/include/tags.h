#pragma once

#include <string>
#include <vector>

struct TagHit {
  std::string name;
  std::string path;
  int line = 0;           // 1-based; 0 = search
  std::string pattern;    // ex search, without /^ $/
};

class Tags {
 public:
  bool load();
  void clear();
  bool empty() const { return hits_.empty(); }
  const std::string& error() const { return err_; }
  const std::string& file() const { return file_; }
  std::vector<TagHit> find(const std::string& name) const;
  std::vector<TagHit> in_file(const std::string& path) const;

 private:
  bool parse(const std::string& path);
  static std::string find_tags();

  std::string file_;
  std::string err_;
  std::vector<TagHit> hits_;
};

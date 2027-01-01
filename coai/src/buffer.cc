#include "buffer.h"

#include "filetype.h"
#include "indent.h"
#include "utf8.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <sys/stat.h>

Buffer::Buffer() { lines_.emplace_back(); }

void Buffer::capture_disk() {
  disk_ok_ = false;
  disk_sec_ = 0;
  disk_nsec_ = 0;
  disk_size_ = -1;
  if (path_.empty()) return;
  struct stat st {};
  if (stat(path_.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return;
  disk_sec_ = static_cast<int64_t>(st.st_mtim.tv_sec);
  disk_nsec_ = static_cast<int64_t>(st.st_mtim.tv_nsec);
  disk_size_ = static_cast<int64_t>(st.st_size);
  disk_ok_ = true;
}

bool Buffer::disk_changed() const {
  if (path_.empty()) return false;
  struct stat st {};
  bool exists = stat(path_.c_str(), &st) == 0 && S_ISREG(st.st_mode);
  if (!disk_ok_) return exists;
  if (!exists) return true;
  return static_cast<int64_t>(st.st_mtim.tv_sec) != disk_sec_ ||
         static_cast<int64_t>(st.st_mtim.tv_nsec) != disk_nsec_ ||
         static_cast<int64_t>(st.st_size) != disk_size_;
}

void Buffer::detect() {
  ft_ = detect_filetype(path_, lines_);
  indent_ = detect_indent(path_, lines_, ft_);
  syn_on_ = true;
  syn_state_.clear();
  syn_tok_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::ensure_state() const {
  if (!syn_on_) return;
  if (syn_state_.size() == lines_.size() + 1) return;
  syn_state_.assign(lines_.size() + 1, 0);
  int st = 0;
  for (size_t i = 0; i < lines_.size(); ++i) {
    st = highlight_line(ft_, lines_[i], st, nullptr);
    syn_state_[i + 1] = st;
  }
  syn_row_ = static_cast<size_t>(-1);
}

Syn Buffer::syn_at(size_t row, size_t col) const {
  if (!syn_on_) return Syn::Text;
  ensure_state();
  if (row >= lines_.size()) return Syn::Text;
  if (row != syn_row_) {
    int st = row < syn_state_.size() ? syn_state_[row] : 0;
    highlight_line(ft_, lines_[row], st, &syn_tok_);
    syn_row_ = row;
  }
  if (col >= syn_tok_.size()) return Syn::Text;
  return syn_tok_[col];
}

void Buffer::new_file(const std::string& path) {
  path_ = path;
  lines_.clear();
  lines_.emplace_back();
  dirty_ = false;
  binary_ = false;
  ++rev_;
  detect();
  capture_disk();
}

void Buffer::set_path(const std::string& path) {
  path_ = path;
  detect();
  capture_disk();
}

void Buffer::set_line(size_t i, std::string s) {
  if (i >= lines_.size()) return;
  lines_[i] = std::move(s);
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::replace_all(std::vector<std::string> lines, bool dirty) {
  if (lines.empty()) lines.emplace_back();
  lines_ = std::move(lines);
  dirty_ = dirty;
  ++rev_;
  syn_state_.clear();
  syn_tok_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

bool Buffer::load(const std::string& path, bool hex) {
  std::string p = path;
  struct stat st {};
  if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
  if (is_compressed(p)) return false;
  constexpr off_t kMax = 32 * 1024 * 1024;
  if (st.st_size < 0 || st.st_size > kMax) return false;

  std::ifstream in(p, std::ios::binary);
  if (!in) return false;
  std::string raw;
  raw.resize(static_cast<size_t>(st.st_size));
  if (st.st_size > 0) in.read(&raw[0], st.st_size);
  if (!in && !in.eof()) return false;
  if (is_compressed_bytes(raw.data(), raw.size())) return false;

  bool bin = hex;
  std::vector<std::string> fresh;
  if (bin) {
    constexpr size_t kW = 16;
    char hex[80];
    for (size_t off = 0; off < raw.size(); off += kW) {
      size_t n = raw.size() - off;
      if (n > kW) n = kW;
      int used = std::snprintf(hex, sizeof(hex), "%08zx  ", off);
      std::string row(hex, used > 0 ? static_cast<size_t>(used) : 0);
      for (size_t i = 0; i < kW; ++i) {
        if (i < n) {
          std::snprintf(hex, sizeof(hex), "%02x ", static_cast<unsigned char>(raw[off + i]));
          row += hex;
        } else {
          row += "   ";
        }
        if (i == 7) row += ' ';
      }
      row += " |";
      for (size_t i = 0; i < n; ++i) {
        unsigned char c = static_cast<unsigned char>(raw[off + i]);
        row += (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
      }
      row += '|';
      fresh.push_back(std::move(row));
    }
    if (fresh.empty()) fresh.emplace_back();
  } else {
    std::string cur;
    for (size_t i = 0; i < raw.size(); ++i) {
      if (raw[i] == '\n') {
        if (!cur.empty() && cur.back() == '\r') cur.pop_back();
        if (cur.size() > 1024 * 1024) cur.resize(1024 * 1024);
        fresh.push_back(std::move(cur));
        cur.clear();
      } else {
        cur += raw[i];
      }
    }
    if (!cur.empty() || fresh.empty()) {
      if (!cur.empty() && cur.back() == '\r') cur.pop_back();
      fresh.push_back(std::move(cur));
    }
  }

  syn_on_ = false;
  syn_state_.clear();
  syn_tok_.clear();
  syn_row_ = static_cast<size_t>(-1);
  lines_.swap(fresh);
  path_ = std::move(p);
  dirty_ = false;
  ++rev_;
  binary_ = bin;
  if (bin) {
    ft_ = "xxd";
    syn_on_ = false;
    indent_ = IndentStyle{};
  } else {
    detect();
  }
  capture_disk();
  return true;
}

bool Buffer::save() { return save_as(path_); }

bool Buffer::save_as(const std::string& path) {
  if (binary_) return false;
  if (path.empty()) return false;
  std::ofstream out(path, std::ios::binary);
  if (!out) return false;
  for (size_t i = 0; i < lines_.size(); ++i) {
    out << lines_[i];
    if (i + 1 < lines_.size()) out << '\n';
  }
  if (!out) return false;
  path_ = path;
  dirty_ = false;
  detect();
  capture_disk();
  return true;
}

void Buffer::insert(size_t row, size_t col, char32_t ch) {
  if (row >= lines_.size()) return;
  char enc[4];
  size_t n = utf8_encode(ch, enc);
  if (col > lines_[row].size()) col = lines_[row].size();
  lines_[row].insert(col, enc, n);
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::insert_str(size_t row, size_t col, const std::string& s) {
  if (row >= lines_.size()) return;
  if (col > lines_[row].size()) col = lines_[row].size();
  lines_[row].insert(col, s);
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::erase(size_t row, size_t col) {
  if (row >= lines_.size()) return;
  if (col >= lines_[row].size()) return;
  size_t n = utf8_next(lines_[row], col) - col;
  lines_[row].erase(col, n);
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::backspace(size_t* row, size_t* col) {
  if (*row >= lines_.size()) return;
  if (*col > 0) {
    size_t p = utf8_prev(lines_[*row], *col);
    lines_[*row].erase(p, *col - p);
    *col = p;
    dirty_ = true;
    ++rev_;
    syn_state_.clear();
    syn_row_ = static_cast<size_t>(-1);
    return;
  }
  if (*row == 0) return;
  size_t prev_len = lines_[*row - 1].size();
  lines_[*row - 1] += lines_[*row];
  lines_.erase(lines_.begin() + static_cast<std::ptrdiff_t>(*row));
  *row -= 1;
  *col = prev_len;
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::split(size_t row, size_t col) {
  if (row >= lines_.size()) return;
  if (col > lines_[row].size()) col = lines_[row].size();
  std::string rest = lines_[row].substr(col);
  lines_[row].resize(col);
  lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(row + 1), rest);
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::join(size_t row) {
  if (row + 1 >= lines_.size()) return;
  lines_[row] += lines_[row + 1];
  lines_.erase(lines_.begin() + static_cast<std::ptrdiff_t>(row + 1));
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::erase_lines(size_t from, size_t n) {
  if (from >= lines_.size() || n == 0) return;
  if (from + n > lines_.size()) n = lines_.size() - from;
  lines_.erase(lines_.begin() + static_cast<std::ptrdiff_t>(from),
               lines_.begin() + static_cast<std::ptrdiff_t>(from + n));
  if (lines_.empty()) lines_.emplace_back();
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

void Buffer::insert_line(size_t row, std::string s) {
  if (row > lines_.size()) row = lines_.size();
  lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(row), std::move(s));
  dirty_ = true;
  ++rev_;
  syn_state_.clear();
  syn_row_ = static_cast<size_t>(-1);
}

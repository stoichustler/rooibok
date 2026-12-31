#pragma once

#include "theme.h"

#include <string>
#include <sys/types.h>
#include <vector>

class Shell {
 public:
  struct Cell {
    char32_t ch = U' ';
    Rgb fg = kTheme.text_primary;
    Rgb bg = kTheme.bg_base;
  };

  Shell() = default;
  ~Shell();

  Shell(const Shell&) = delete;
  Shell& operator=(const Shell&) = delete;

  bool start(int rows, int cols);
  void stop();
  bool alive() const { return master_ >= 0; }
  int fd() const { return master_; }

  void resize(int rows, int cols);
  void feed(const char* data, size_t n);
  bool write_bytes(const char* data, size_t n);
  bool write_key(int k);

  int rows() const { return rows_; }
  int cols() const { return cols_; }
  int cy() const { return cy_; }
  int cx() const { return cx_; }
  int scroll() const { return scroll_; }
  void scroll_by(int n);
  const Cell& at(int y, int x) const;

 private:
  void put(char32_t ch);
  void newline();
  void backspace();
  void carriage();
  void erase_line(int mode);
  void erase_display(int mode);
  void scroll_up();
  void ensure_hist();
  void parse_csi(const std::string& seq);
  void insert_cells(int n);
  void delete_cells(int n);
  Cell* cell(int y, int x);

  int master_ = -1;
  pid_t pid_ = -1;
  int rows_ = 24;
  int cols_ = 80;
  int cy_ = 0;
  int cx_ = 0;
  int saved_y_ = 0;
  int saved_x_ = 0;
  int scroll_ = 0;
  std::vector<std::vector<Cell>> hist_;
  std::string esc_;
  int esc_state_ = 0;  // 0 ground, 1 esc, 2 csi
  Rgb fg_ = kTheme.text_primary;
  Rgb bg_ = kTheme.bg_base;
};

#pragma once

#include "theme.h"

#include <string>
#include <vector>

struct Cell {
  char32_t ch = U' ';
  Rgb fg = kTheme.text_primary;
  Rgb bg = kTheme.bg_base;
  bool reverse = false;
  bool bold = false;
};

class Term {
 public:
  Term();
  ~Term();

  Term(const Term&) = delete;
  Term& operator=(const Term&) = delete;

  bool ok() const { return ok_; }
  int rows() const { return rows_; }
  int cols() const { return cols_; }

  void resize();
  void clear();
  void put(int y, int x, char32_t ch, Rgb fg, Rgb bg, bool reverse = false, bool bold = false);
  void put_str(int y, int x, const std::string& s, Rgb fg, Rgb bg, bool reverse = false,
               bool bold = false);
  void fill_row(int y, int x, int n, Rgb bg);
  void dim();  // grey the current frame (popup backdrop)
  void cursor(int y, int x);
  void hide_cursor();
  void present();
  void copy_clipboard(const std::string& text);  // OSC 52 + local clipboard
  std::string paste_clipboard();  // local tools, then OSC 52 query, then last copy
  const std::string& last_paste() const { return paste_; }
  void mouse_tracking(bool on);
  void mouse_any_event(bool on);  // 1003: capture drags so the host cannot native-select
  static void emergency_leave();  // restore tty from a crash handler

  struct Mouse {
    int y = 0;  // 0-based cell
    int x = 0;
    int button = 0;  // 0 left, 1 mid, 2 right, 64 wheel up, 65 wheel down
    bool motion = false;
    bool shift = false;
    bool press = true;
  };

  bool last_mouse(Mouse* out) const;

  // Returns 0 on timeout, -1 on error, else a key code.
  // ASCII / Unicode codepoint for printable. Specials: see kKey*.
  int read_key(int timeout_ms = -1);

  static constexpr int kKeyEsc = 0x1b;
  static constexpr int kKeyEnter = '\r';
  static constexpr int kKeyTab = '\t';
  static constexpr int kKeyBackspace = 0x7f;
  static constexpr int kKeyUp = 0x1000;
  static constexpr int kKeyDown = 0x1001;
  static constexpr int kKeyLeft = 0x1002;
  static constexpr int kKeyRight = 0x1003;
  static constexpr int kKeyHome = 0x1004;
  static constexpr int kKeyEnd = 0x1005;
  static constexpr int kKeyPgUp = 0x1006;
  static constexpr int kKeyPgDn = 0x1007;
  static constexpr int kKeyDel = 0x1008;
  static constexpr int kKeyCtrlC = 0x03;
  static constexpr int kKeyCtrlD = 0x04;
  static constexpr int kKeyCtrlU = 0x15;
  static constexpr int kKeyCtrlV = 0x16;
  static constexpr int kKeyCtrlW = 0x17;
  static constexpr int kKeyCtrlN = 0x0e;
  static constexpr int kKeyCtrlP = 0x10;
  static constexpr int kKeyCtrlR = 0x12;
  static constexpr int kKeyMouse = 0x2000;
  static constexpr int kKeyPaste = 0x2001;

 private:
  void enter();
  void leave();
  int decode_escape();
  int decode_mouse();

  bool ok_ = false;
  bool raw_ = false;
  int rows_ = 24;
  int cols_ = 80;
  std::vector<Cell> cur_;
  std::vector<Cell> prev_;
  bool first_ = true;
  int cy_ = 0;
  int cx_ = 0;
  bool cursor_on_ = true;
  Mouse mouse_{};
  bool have_mouse_ = false;
  int unread_ = 0;
  bool have_unread_ = false;
  std::string clip_;
  std::string paste_;
  std::string unread_seq_;
  size_t unread_i_ = 0;

  int read_byte(int timeout_ms);
  int read_bracketed_paste();
  std::string osc52_query();
  static bool local_display();
};

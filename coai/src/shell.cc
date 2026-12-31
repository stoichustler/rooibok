#include "shell.h"

#include "term.h"
#include "utf8.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>

namespace {
constexpr int kMaxHist = 2000;

Rgb ansi16(int n) {
  static const Rgb k[] = {
      {0, 0, 0},       {180, 50, 50},   {50, 160, 80},  {180, 140, 50},
      {70, 110, 200},  {160, 80, 180},  {50, 160, 180}, {200, 200, 200},
      {80, 80, 80},    {220, 80, 80},   {80, 200, 120}, {220, 200, 80},
      {100, 150, 240}, {196, 92, 168},  {80, 200, 220}, {232, 230, 227},
  };
  if (n < 0) n = 0;
  if (n > 15) n = 15;
  return k[n];
}
}  // namespace

Shell::~Shell() { stop(); }

bool Shell::start(int rows, int cols) {
  stop();
  rows_ = std::max(1, rows);
  cols_ = std::max(1, cols);
  cy_ = cx_ = scroll_ = 0;
  hist_.clear();
  ensure_hist();
  esc_.clear();
  esc_state_ = 0;
  fg_ = kTheme.text_primary;
  bg_ = kTheme.bg_base;

  int m = posix_openpt(O_RDWR | O_NOCTTY);
  if (m < 0) return false;
  if (grantpt(m) < 0 || unlockpt(m) < 0) {
    close(m);
    return false;
  }
  const char* sn = ptsname(m);
  if (!sn) {
    close(m);
    return false;
  }
  pid_t pid = fork();
  if (pid < 0) {
    close(m);
    return false;
  }
  if (pid == 0) {
    close(m);
    setsid();
    int s = open(sn, O_RDWR);
    if (s < 0) _exit(127);
    ioctl(s, TIOCSCTTY, 0);
    dup2(s, 0);
    dup2(s, 1);
    dup2(s, 2);
    if (s > 2) close(s);
    winsize ws {};
    ws.ws_row = static_cast<unsigned short>(rows_);
    ws.ws_col = static_cast<unsigned short>(cols_);
    ioctl(0, TIOCSWINSZ, &ws);
    const char* sh = std::getenv("SHELL");
    if (!sh || !sh[0]) sh = "/bin/sh";
    setenv("TERM", "xterm-256color", 1);
    execl(sh, sh, static_cast<char*>(nullptr));
    _exit(127);
  }
  int flags = fcntl(m, F_GETFL, 0);
  if (flags >= 0) fcntl(m, F_SETFL, flags | O_NONBLOCK);
  master_ = m;
  pid_ = pid;
  return true;
}

void Shell::stop() {
  if (master_ >= 0) {
    close(master_);
    master_ = -1;
  }
  if (pid_ > 0) {
    kill(pid_, SIGHUP);
    int st = 0;
    waitpid(pid_, &st, WNOHANG);
    pid_ = -1;
  }
}

void Shell::resize(int rows, int cols) {
  rows_ = std::max(1, rows);
  cols_ = std::max(1, cols);
  ensure_hist();
  if (cy_ >= rows_) cy_ = rows_ - 1;
  if (cx_ >= cols_) cx_ = cols_ - 1;
  if (master_ >= 0) {
    winsize ws {};
    ws.ws_row = static_cast<unsigned short>(rows_);
    ws.ws_col = static_cast<unsigned short>(cols_);
    ioctl(master_, TIOCSWINSZ, &ws);
  }
}

void Shell::ensure_hist() {
  if (static_cast<int>(hist_.size()) < rows_) hist_.resize(static_cast<size_t>(rows_));
  for (auto& row : hist_) {
    if (static_cast<int>(row.size()) < cols_) row.resize(static_cast<size_t>(cols_));
  }
}

Shell::Cell* Shell::cell(int y, int x) {
  if (y < 0 || x < 0) return nullptr;
  ensure_hist();
  int gy = static_cast<int>(hist_.size()) - rows_ + y;
  if (gy < 0) gy = 0;
  if (gy >= static_cast<int>(hist_.size())) {
    hist_.resize(static_cast<size_t>(gy + 1));
  }
  if (static_cast<int>(hist_[static_cast<size_t>(gy)].size()) < cols_)
    hist_[static_cast<size_t>(gy)].resize(static_cast<size_t>(cols_));
  if (x >= cols_) return nullptr;
  return &hist_[static_cast<size_t>(gy)][static_cast<size_t>(x)];
}

const Shell::Cell& Shell::at(int y, int x) const {
  static Cell blank;
  if (y < 0 || x < 0 || x >= cols_) return blank;
  int top = static_cast<int>(hist_.size()) - rows_ - scroll_;
  if (top < 0) top = 0;
  int gy = top + y;
  if (gy < 0 || gy >= static_cast<int>(hist_.size())) return blank;
  const auto& row = hist_[static_cast<size_t>(gy)];
  if (x >= static_cast<int>(row.size())) return blank;
  return row[static_cast<size_t>(x)];
}

void Shell::scroll_by(int n) {
  int maxs = static_cast<int>(hist_.size()) - rows_;
  if (maxs < 0) maxs = 0;
  scroll_ += n;
  if (scroll_ < 0) scroll_ = 0;
  if (scroll_ > maxs) scroll_ = maxs;
}

void Shell::scroll_up() {
  hist_.emplace_back();
  hist_.back().assign(static_cast<size_t>(cols_), Cell{});
  if (static_cast<int>(hist_.size()) > kMaxHist + rows_) {
    hist_.erase(hist_.begin(), hist_.begin() + (hist_.size() - static_cast<size_t>(kMaxHist + rows_)));
  }
}

void Shell::put(char32_t ch) {
  int w = rune_width(ch);
  if (w <= 0) w = 1;
  if (cx_ + w > cols_) {
    cx_ = 0;
    newline();
  }
  if (Cell* c = cell(cy_, cx_)) {
    c->ch = ch ? ch : U' ';
    c->fg = fg_;
    c->bg = bg_;
  }
  if (w == 2) {
    if (Cell* c = cell(cy_, cx_ + 1)) {
      c->ch = 0;
      c->fg = fg_;
      c->bg = bg_;
    }
  }
  cx_ += w;
}

void Shell::insert_cells(int n) {
  if (n < 1) n = 1;
  Cell* row0 = cell(cy_, 0);
  if (!row0) return;
  ensure_hist();
  int gy = static_cast<int>(hist_.size()) - rows_ + cy_;
  if (gy < 0 || gy >= static_cast<int>(hist_.size())) return;
  auto& row = hist_[static_cast<size_t>(gy)];
  if (static_cast<int>(row.size()) < cols_) row.resize(static_cast<size_t>(cols_));
  int from = cx_;
  if (from >= cols_) return;
  int keep = cols_ - from - n;
  if (keep > 0)
    std::memmove(&row[static_cast<size_t>(from + n)], &row[static_cast<size_t>(from)],
                 static_cast<size_t>(keep) * sizeof(Cell));
  for (int i = 0; i < n && from + i < cols_; ++i) row[static_cast<size_t>(from + i)] = Cell{};
}

void Shell::delete_cells(int n) {
  if (n < 1) n = 1;
  ensure_hist();
  int gy = static_cast<int>(hist_.size()) - rows_ + cy_;
  if (gy < 0 || gy >= static_cast<int>(hist_.size())) return;
  auto& row = hist_[static_cast<size_t>(gy)];
  if (static_cast<int>(row.size()) < cols_) row.resize(static_cast<size_t>(cols_));
  int from = cx_;
  if (from >= cols_) return;
  int keep = cols_ - from - n;
  if (keep > 0)
    std::memmove(&row[static_cast<size_t>(from)], &row[static_cast<size_t>(from + n)],
                 static_cast<size_t>(keep) * sizeof(Cell));
  for (int i = std::max(from, cols_ - n); i < cols_; ++i) row[static_cast<size_t>(i)] = Cell{};
}

void Shell::newline() {
  cy_ += 1;
  if (cy_ >= rows_) {
    cy_ = rows_ - 1;
    scroll_up();
  }
}

void Shell::backspace() {
  if (cx_ > 0) --cx_;
}

void Shell::carriage() { cx_ = 0; }

void Shell::erase_line(int mode) {
  int from = 0, to = cols_;
  if (mode == 0) from = cx_;
  else if (mode == 1) to = cx_ + 1;
  for (int x = from; x < to; ++x) {
    if (Cell* c = cell(cy_, x)) *c = Cell{};
  }
}

void Shell::erase_display(int mode) {
  if (mode == 2 || mode == 3) {
    for (int y = 0; y < rows_; ++y)
      for (int x = 0; x < cols_; ++x)
        if (Cell* c = cell(y, x)) *c = Cell{};
    return;
  }
  if (mode == 0) {
    erase_line(0);
    for (int y = cy_ + 1; y < rows_; ++y)
      for (int x = 0; x < cols_; ++x)
        if (Cell* c = cell(y, x)) *c = Cell{};
  }
}

void Shell::parse_csi(const std::string& seq) {
  if (seq.empty()) return;
  char cmd = seq.back();
  std::vector<int> ps;
  int v = 0;
  bool any = false;
  for (size_t i = 0; i + 1 < seq.size(); ++i) {
    char c = seq[i];
    if (c >= '0' && c <= '9') {
      v = v * 10 + (c - '0');
      any = true;
    } else if (c == ';') {
      ps.push_back(any ? v : 0);
      v = 0;
      any = false;
    }
  }
  ps.push_back(any ? v : 0);
  auto p = [&](size_t i, int d) { return i < ps.size() ? ps[i] : d; };

  switch (cmd) {
    case 'A':
      cy_ = std::max(0, cy_ - std::max(1, p(0, 1)));
      break;
    case 'B':
      cy_ = std::min(rows_ - 1, cy_ + std::max(1, p(0, 1)));
      break;
    case 'C':
      cx_ = std::min(cols_ - 1, cx_ + std::max(1, p(0, 1)));
      break;
    case 'D':
      cx_ = std::max(0, cx_ - std::max(1, p(0, 1)));
      break;
    case 'H':
    case 'f': {
      int r = std::max(1, p(0, 1)) - 1;
      int c = std::max(1, p(1, 1)) - 1;
      cy_ = std::min(rows_ - 1, r);
      cx_ = std::min(cols_ - 1, c);
      break;
    }
    case 'J':
      erase_display(p(0, 0));
      break;
    case 'K':
      erase_line(p(0, 0));
      break;
    case '@':
      insert_cells(p(0, 1));
      break;
    case 'P':
      delete_cells(p(0, 1));
      break;
    case 'G':
      cx_ = std::min(cols_ - 1, std::max(0, p(0, 1) - 1));
      break;
    case 'm': {
      if (ps.size() == 1 && ps[0] == 0) {
        fg_ = kTheme.text_primary;
        bg_ = kTheme.bg_base;
        break;
      }
      for (size_t i = 0; i < ps.size(); ++i) {
        int n = ps[i];
        if (n == 0) {
          fg_ = kTheme.text_primary;
          bg_ = kTheme.bg_base;
        } else if (n == 1) {
          // bold: ignore
        } else if (n >= 30 && n <= 37) {
          fg_ = ansi16(n - 30);
        } else if (n >= 90 && n <= 97) {
          fg_ = ansi16(n - 90 + 8);
        } else if (n >= 40 && n <= 47) {
          bg_ = ansi16(n - 40);
        } else if (n >= 100 && n <= 107) {
          bg_ = ansi16(n - 100 + 8);
        } else if (n == 39) {
          fg_ = kTheme.text_primary;
        } else if (n == 49) {
          bg_ = kTheme.bg_base;
        } else if (n == 38 && i + 2 < ps.size() && ps[i + 1] == 5) {
          fg_ = ansi16(ps[i + 2] & 15);
          i += 2;
        } else if (n == 48 && i + 2 < ps.size() && ps[i + 1] == 5) {
          bg_ = ansi16(ps[i + 2] & 15);
          i += 2;
        } else if (n == 38 && i + 4 < ps.size() && ps[i + 1] == 2) {
          fg_ = {static_cast<uint8_t>(ps[i + 2]), static_cast<uint8_t>(ps[i + 3]),
                 static_cast<uint8_t>(ps[i + 4])};
          i += 4;
        } else if (n == 48 && i + 4 < ps.size() && ps[i + 1] == 2) {
          bg_ = {static_cast<uint8_t>(ps[i + 2]), static_cast<uint8_t>(ps[i + 3]),
                 static_cast<uint8_t>(ps[i + 4])};
          i += 4;
        }
      }
      break;
    }
    default:
      break;
  }
}

void Shell::feed(const char* data, size_t n) {
  scroll_ = 0;
  size_t i = 0;
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(data[i]);
    if (esc_state_ == 1) {
      if (c == '[') {
        esc_state_ = 2;
        esc_.clear();
        ++i;
        continue;
      }
      if (c == ']') {  // OSC: skip to BEL / ST
        esc_state_ = 3;
        ++i;
        continue;
      }
      if (c == '7') {
        saved_y_ = cy_;
        saved_x_ = cx_;
        esc_state_ = 0;
        ++i;
        continue;
      }
      if (c == '8') {
        cy_ = saved_y_;
        cx_ = saved_x_;
        esc_state_ = 0;
        ++i;
        continue;
      }
      esc_state_ = 0;
      ++i;
      continue;
    }
    if (esc_state_ == 2) {
      if (c >= 0x40 && c <= 0x7e) {
        esc_.push_back(static_cast<char>(c));
        parse_csi(esc_);
        esc_.clear();
        esc_state_ = 0;
      } else {
        esc_.push_back(static_cast<char>(c));
        if (esc_.size() > 64) {
          esc_.clear();
          esc_state_ = 0;
        }
      }
      ++i;
      continue;
    }
    if (esc_state_ == 3) {
      if (c == 0x07) esc_state_ = 0;
      else if (c == 0x1b) esc_state_ = 4;
      ++i;
      continue;
    }
    if (esc_state_ == 4) {
      esc_state_ = (c == '\\') ? 0 : 3;
      ++i;
      continue;
    }
    if (c == 0x1b) {
      esc_state_ = 1;
      ++i;
      continue;
    }
    if (c == '\r') {
      carriage();
      ++i;
      continue;
    }
    if (c == '\n') {
      newline();
      ++i;
      continue;
    }
    if (c == '\b' || c == 0x7f) {
      backspace();
      ++i;
      continue;
    }
    if (c == '\t') {
      int next = (cx_ / 8 + 1) * 8;
      if (next >= cols_) next = cols_ - 1;
      cx_ = next;
      ++i;
      continue;
    }
    if (c == 0x0f || c == 0x0e || c == 0x07) {
      ++i;
      continue;
    }
    char32_t cp;
    size_t used = utf8_decode(data + i, n - i, &cp);
    if (!used) break;
    if (rune_width(cp) > 0) put(cp);
    i += used;
  }
}

bool Shell::write_bytes(const char* data, size_t n) {
  if (master_ < 0) return false;
  while (n) {
    ssize_t w = ::write(master_, data, n);
    if (w < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) return true;
      return false;
    }
    data += w;
    n -= static_cast<size_t>(w);
  }
  return true;
}

bool Shell::write_key(int k) {
  if (master_ < 0) return false;
  if (k == Term::kKeyEnter) return write_bytes("\r", 1);
  if (k == Term::kKeyBackspace) return write_bytes("\x7f", 1);
  if (k == Term::kKeyTab) return write_bytes("\t", 1);
  if (k == Term::kKeyEsc) return write_bytes("\x1b", 1);
  if (k == Term::kKeyUp) return write_bytes("\x1b[A", 3);
  if (k == Term::kKeyDown) return write_bytes("\x1b[B", 3);
  if (k == Term::kKeyRight) return write_bytes("\x1b[C", 3);
  if (k == Term::kKeyLeft) return write_bytes("\x1b[D", 3);
  if (k == Term::kKeyHome) return write_bytes("\x1b[H", 3);
  if (k == Term::kKeyEnd) return write_bytes("\x1b[F", 3);
  if (k == Term::kKeyDel) return write_bytes("\x1b[3~", 4);
  if (k == Term::kKeyPgUp) {
    scroll_by(rows_ / 2);
    return true;
  }
  if (k == Term::kKeyPgDn) {
    scroll_by(-(rows_ / 2));
    return true;
  }
  if (k > 0 && k < 0x110000 && k != Term::kKeyMouse) {
    char enc[4];
    size_t n = utf8_encode(static_cast<char32_t>(k), enc);
    return write_bytes(enc, n);
  }
  return true;
}

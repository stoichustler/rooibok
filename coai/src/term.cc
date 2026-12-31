#include "term.h"

#include "utf8.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <poll.h>

#include <string>

namespace {

termios g_orig;
bool g_have_orig = false;
volatile sig_atomic_t g_winch = 0;

void on_winch(int) { g_winch = 1; }

int write_all(const char* p, size_t n) {
  while (n) {
    ssize_t w = ::write(STDOUT_FILENO, p, n);
    if (w < 0) return -1;
    p += w;
    n -= static_cast<size_t>(w);
  }
  return 0;
}

bool pipe_to(const char* const argv[], const std::string& text) {
  int fds[2];
  if (pipe(fds) < 0) return false;
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return false;
  }
  if (pid == 0) {
    close(fds[1]);
    if (dup2(fds[0], STDIN_FILENO) < 0) _exit(127);
    close(fds[0]);
    int null = open("/dev/null", O_WRONLY);
    if (null >= 0) {
      dup2(null, STDOUT_FILENO);
      dup2(null, STDERR_FILENO);
      if (null > 2) close(null);
    }
    execvp(argv[0], const_cast<char* const*>(argv));
    _exit(127);
  }
  close(fds[0]);
  const char* p = text.data();
  size_t n = text.size();
  bool ok = true;
  while (n) {
    ssize_t w = ::write(fds[1], p, n);
    if (w < 0) {
      ok = false;
      break;
    }
    p += w;
    n -= static_cast<size_t>(w);
  }
  close(fds[1]);
  int st = 0;
  if (waitpid(pid, &st, 0) < 0) return false;
  return ok && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

std::string pipe_from(const char* const argv[]) {
  int fds[2];
  if (pipe(fds) < 0) return {};
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return {};
  }
  if (pid == 0) {
    close(fds[0]);
    if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(127);
    close(fds[1]);
    int null = open("/dev/null", O_RDONLY);
    if (null >= 0) {
      dup2(null, STDIN_FILENO);
      if (null > 2) close(null);
    }
    int enull = open("/dev/null", O_WRONLY);
    if (enull >= 0) {
      dup2(enull, STDERR_FILENO);
      if (enull > 2) close(enull);
    }
    execvp(argv[0], const_cast<char* const*>(argv));
    _exit(127);
  }
  close(fds[1]);
  std::string out;
  char buf[4096];
  for (;;) {
    ssize_t n = ::read(fds[0], buf, sizeof(buf));
    if (n <= 0) break;
    out.append(buf, static_cast<size_t>(n));
    if (out.size() > 1u << 20) break;
  }
  close(fds[0]);
  int st = 0;
  waitpid(pid, &st, 0);
  if (!(WIFEXITED(st) && WEXITSTATUS(st) == 0)) return {};
  return out;
}

std::string b64_encode(const std::string& text) {
  static const char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string b64;
  b64.reserve((text.size() + 2) / 3 * 4);
  size_t i = 0;
  while (i + 2 < text.size()) {
    unsigned n = (static_cast<unsigned char>(text[i]) << 16) |
                 (static_cast<unsigned char>(text[i + 1]) << 8) |
                 static_cast<unsigned char>(text[i + 2]);
    b64.push_back(kTab[(n >> 18) & 63]);
    b64.push_back(kTab[(n >> 12) & 63]);
    b64.push_back(kTab[(n >> 6) & 63]);
    b64.push_back(kTab[n & 63]);
    i += 3;
  }
  if (i < text.size()) {
    unsigned n = static_cast<unsigned char>(text[i]) << 16;
    if (i + 1 < text.size()) n |= static_cast<unsigned char>(text[i + 1]) << 8;
    b64.push_back(kTab[(n >> 18) & 63]);
    b64.push_back(kTab[(n >> 12) & 63]);
    b64.push_back(i + 1 < text.size() ? kTab[(n >> 6) & 63] : '=');
    b64.push_back('=');
  }
  return b64;
}

int b64_val(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

std::string b64_decode(const std::string& s) {
  std::string out;
  int acc = 0, n = 0;
  for (char c : s) {
    if (c == '=' || c == '\n' || c == '\r') break;
    int v = b64_val(c);
    if (v < 0) continue;
    acc = (acc << 6) | v;
    n += 6;
    if (n >= 8) {
      n -= 8;
      out.push_back(static_cast<char>((acc >> n) & 0xff));
    }
  }
  return out;
}

bool ssh_session() {
  const char* v = std::getenv("SSH_CONNECTION");
  if (v && v[0]) return true;
  v = std::getenv("SSH_TTY");
  return v && v[0];
}

bool local_display_env() {
  if (ssh_session()) return false;
  const char* wl = std::getenv("WAYLAND_DISPLAY");
  if (wl && wl[0]) return true;
  const char* d = std::getenv("DISPLAY");
  return d && d[0];
}

void copy_local(const std::string& text) {
  if (local_display_env() && std::getenv("WAYLAND_DISPLAY")) {
    const char* wl[] = {"wl-copy", nullptr};
    if (pipe_to(wl, text)) return;
  }
  if (local_display_env() && std::getenv("DISPLAY")) {
    const char* xclip[] = {"xclip", "-selection", "clipboard", nullptr};
    if (pipe_to(xclip, text)) return;
    const char* xsel[] = {"xsel", "--clipboard", "--input", nullptr};
    if (pipe_to(xsel, text)) return;
  }
  if (!ssh_session()) {
    const char* pb[] = {"pbcopy", nullptr};
    pipe_to(pb, text);
  }
}

}  // namespace

bool Term::local_display() { return local_display_env(); }

Term::Term() { enter(); }

Term::~Term() { leave(); }

void Term::enter() {
  if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return;
  if (tcgetattr(STDIN_FILENO, &g_orig) < 0) return;
  g_have_orig = true;
  termios raw = g_orig;
  raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
  raw.c_oflag &= ~(OPOST);
  raw.c_cflag |= CS8;
  raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
  raw.c_cc[VMIN] = 1;
  raw.c_cc[VTIME] = 0;
  if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) < 0) return;
  raw_ = true;

  (void)color_level();  // cache env before any SIGWINCH
  struct sigaction sa {};
  sa.sa_handler = on_winch;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART;
  sigaction(SIGWINCH, &sa, nullptr);

  std::string seq =
      "\x1b[?1049h\x1b[?25h\x1b[?1l\x1b[?1000h\x1b[?1002h\x1b[?1006h\x1b[?2004h\x1b[2J\x1b[H";
  seq += osc_cursor(kTheme.accent);
  write_all(seq.data(), seq.size());
  ok_ = true;
  resize();
}

void Term::emergency_leave() {
  const char seq[] =
      "\x1b]112\x07\x1b[0m\x1b[?2004l\x1b[?1006l\x1b[?1002l\x1b[?1000l\x1b[?1049l\x1b[?25h";
  write_all(seq, sizeof(seq) - 1);
  if (g_have_orig) tcsetattr(STDIN_FILENO, TCSANOW, &g_orig);
}

void Term::leave() {
  if (!raw_) return;
  emergency_leave();
  raw_ = false;
}

void Term::resize() {
  winsize ws {};
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row && ws.ws_col) {
    rows_ = ws.ws_row;
    cols_ = ws.ws_col;
  }
  if (rows_ < 1) rows_ = 1;
  if (cols_ < 1) cols_ = 1;
  cur_.assign(static_cast<size_t>(rows_ * cols_), Cell{});
  prev_.assign(static_cast<size_t>(rows_ * cols_), Cell{});
  first_ = true;
}

void Term::clear() {
  if (g_winch) {
    g_winch = 0;
    resize();
  }
  Cell blank;
  blank.ch = U' ';
  blank.fg = kTheme.text_primary;
  blank.bg = kTheme.bg_base;
  std::fill(cur_.begin(), cur_.end(), blank);
}

void Term::put(int y, int x, char32_t ch, Rgb fg, Rgb bg, bool reverse, bool bold) {
  if (y < 0 || x < 0 || y >= rows_ || x >= cols_) return;
  Cell& c = cur_[static_cast<size_t>(y * cols_ + x)];
  c.ch = ch;  // 0 = skip cell (right half of a wide rune), like Vim ScreenLines
  c.fg = fg;
  c.bg = bg;
  c.reverse = reverse;
  c.bold = bold;
}

void Term::put_str(int y, int x, const std::string& s, Rgb fg, Rgb bg, bool reverse, bool bold) {
  size_t i = 0;
  int col = x;
  while (i < s.size() && col < cols_) {
    char32_t cp;
    size_t n = utf8_decode(s.data() + i, s.size() - i, &cp);
    if (!n) break;
    int w = rune_width(cp);
    if (w <= 0) {
      i += n;
      continue;
    }
    if (col + w > cols_) break;
    put(y, col, cp, fg, bg, reverse, bold);
    if (w == 2 && col + 1 < cols_) put(y, col + 1, 0, fg, bg, reverse, bold);
    col += w;
    i += n;
  }
}

void Term::fill_row(int y, int x, int n, Rgb bg) {
  for (int i = 0; i < n; ++i) put(y, x + i, U' ', kTheme.text_primary, bg);
}

void Term::dim() {
  const Rgb veil = kTheme.bg_dark;
  auto mix = [](uint8_t a, uint8_t b, int aw, int bw) {
    return static_cast<uint8_t>((a * aw + b * bw) / (aw + bw));
  };
  for (Cell& c : cur_) {
    c.bg.r = mix(c.bg.r, veil.r, 2, 3);
    c.bg.g = mix(c.bg.g, veil.g, 2, 3);
    c.bg.b = mix(c.bg.b, veil.b, 2, 3);
    c.fg.r = mix(c.fg.r, veil.r, 1, 2);
    c.fg.g = mix(c.fg.g, veil.g, 1, 2);
    c.fg.b = mix(c.fg.b, veil.b, 1, 2);
  }
}

void Term::cursor(int y, int x) {
  cy_ = y;
  cx_ = x;
  cursor_on_ = false;  // Vim: invert the glyph, no magenta block
  if (y < 0 || x < 0 || y >= rows_ || x >= cols_) return;
  size_t i = static_cast<size_t>(y * cols_ + x);
  if (cur_[i].ch == 0 && x > 0) {
    --x;
    --i;
  }
  cur_[i].reverse = true;
  if (x + 1 < cols_ && cur_[i + 1].ch == 0) cur_[i + 1].reverse = true;
}

void Term::hide_cursor() { cursor_on_ = false; }

void Term::mouse_tracking(bool on) {
  const char* seq = on ? "\x1b[?1000h\x1b[?1002h\x1b[?1006h" : "\x1b[?1006l\x1b[?1002l\x1b[?1000l";
  write_all(seq, std::strlen(seq));
}

void Term::mouse_any_event(bool on) {
  const char* seq = on ? "\x1b[?1003h" : "\x1b[?1003l";
  write_all(seq, std::strlen(seq));
}

void Term::copy_clipboard(const std::string& text) {
  clip_ = text;
  std::string b64 = b64_encode(text);
  std::string seq = "\x1b]52;c;" + b64 + "\x07";
  write_all(seq.data(), seq.size());
  seq = "\x1b]52;c;" + b64 + "\x1b\\";
  write_all(seq.data(), seq.size());
  copy_local(text);
}

int Term::read_byte(int timeout_ms) {
  if (unread_i_ < unread_seq_.size()) {
    unsigned char c = static_cast<unsigned char>(unread_seq_[unread_i_++]);
    if (unread_i_ >= unread_seq_.size()) {
      unread_seq_.clear();
      unread_i_ = 0;
    }
    return c;
  }
  pollfd p{STDIN_FILENO, POLLIN, 0};
  int pr;
  do {
    pr = poll(&p, 1, timeout_ms);
  } while (pr < 0 && errno == EINTR);
  if (pr == 0) return -2;
  if (pr < 0) return -1;
  unsigned char c;
  ssize_t n;
  do {
    n = ::read(STDIN_FILENO, &c, 1);
  } while (n < 0 && errno == EINTR);
  if (n <= 0) return -1;
  return c;
}

std::string Term::osc52_query() {
  const char seq[] = "\x1b]52;c;?\x07";
  write_all(seq, sizeof(seq) - 1);
  std::string raw;
  raw.reserve(256);
  int idle = 0;
  for (;;) {
    int c = read_byte(idle == 0 ? 200 : 80);
    if (c == -2) {
      if (!raw.empty() && idle > 0) break;
      ++idle;
      if (idle > 4) break;
      continue;
    }
    if (c < 0) break;
    idle = 1;
    raw.push_back(static_cast<char>(c));
    if (raw.size() > 1u << 20) break;
    if ((c == 0x07 && raw.find("\x1b]52") != std::string::npos) ||
        (c == '\\' && raw.size() >= 2 && raw[raw.size() - 2] == 0x1b &&
         raw.find("\x1b]52") != std::string::npos)) {
      break;
    }
  }
  auto pos = raw.find("\x1b]52");
  if (pos == std::string::npos) {
    unread_seq_ = raw;
    unread_i_ = 0;
    return {};
  }
  if (pos > 0) {
    unread_seq_ = raw.substr(0, pos);
    unread_i_ = 0;
  }
  std::string body = raw.substr(pos);
  auto semi = body.find(';', 5);
  if (semi == std::string::npos) return {};
  semi = body.find(';', semi + 1);
  if (semi == std::string::npos) return {};
  size_t start = semi + 1;
  size_t end = body.size();
  if (!body.empty() && body.back() == 0x07) --end;
  else if (body.size() >= 2 && body[body.size() - 2] == 0x1b && body.back() == '\\')
    end -= 2;
  std::string b64 = body.substr(start, end - start);
  if (b64.empty() || b64 == "?") return {};
  return b64_decode(b64);
}

std::string Term::paste_clipboard() {
  if (local_display()) {
    if (std::getenv("WAYLAND_DISPLAY")) {
      const char* wl[] = {"wl-paste", "-n", nullptr};
      std::string s = pipe_from(wl);
      if (!s.empty()) return s;
    }
    if (std::getenv("DISPLAY")) {
      const char* xclip[] = {"xclip", "-selection", "clipboard", "-o", nullptr};
      std::string s = pipe_from(xclip);
      if (!s.empty()) return s;
      const char* xsel[] = {"xsel", "--clipboard", "--output", nullptr};
      s = pipe_from(xsel);
      if (!s.empty()) return s;
    }
    const char* pb[] = {"pbpaste", nullptr};
    std::string s = pipe_from(pb);
    if (!s.empty()) return s;
  }
  std::string s = osc52_query();
  if (!s.empty()) return s;
  return clip_;
}

void Term::present() {
  if (rows_ < 1 || cols_ < 1) return;
  if (static_cast<int>(cur_.size()) != rows_ * cols_) resize();
  std::string out;
  out.reserve(static_cast<size_t>(rows_ * cols_ * 8));
  out += "\x1b[?25l";
  if (first_) {
    out += sgr_reset();
    out += sgr_bg(kTheme.bg_base);
    out += "\x1b[2J\x1b[H";
  }

  Rgb last_fg = {255, 255, 255};
  Rgb last_bg = {0, 0, 0};
  bool last_rev = false;
  bool last_bold = false;
  bool have = false;
  int last_y = -2, last_x = -2;

  auto emit_style = [&](const Cell& c) {
    out += sgr_reset();
    if (c.bold) out += "\x1b[1m";
    if (c.reverse) out += "\x1b[7m";
    out += sgr_fg(c.fg);
    out += sgr_bg(c.bg);
    last_fg = c.fg;
    last_bg = c.bg;
    last_rev = c.reverse;
    last_bold = c.bold;
    have = true;
  };

  for (int y = 0; y < rows_; ++y) {
    for (int x = 0; x < cols_; ++x) {
      const Cell& c = cur_[static_cast<size_t>(y * cols_ + x)];
      const Cell& p = prev_[static_cast<size_t>(y * cols_ + x)];
      if (!first_ && c.ch == p.ch && c.fg.r == p.fg.r && c.fg.g == p.fg.g && c.fg.b == p.fg.b &&
          c.bg.r == p.bg.r && c.bg.g == p.bg.g && c.bg.b == p.bg.b && c.reverse == p.reverse &&
          c.bold == p.bold) {
        continue;
      }
      if (c.ch == 0) {
        // Right half of a wide rune. last_x == x means we just drew a wide
        // glyph that already covers this cell — do not stamp a space over it.
        // Otherwise, if the previous frame had a real glyph here, erase it.
        if (!first_ && p.ch != 0 && last_x != x) {
          if (y != last_y || x != last_x + 1) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH", y + 1, x + 1);
            out += buf;
          }
          Cell sp = c;
          sp.ch = U' ';
          if (!have || sp.reverse != last_rev || sp.bold != last_bold || sp.fg.r != last_fg.r ||
              sp.fg.g != last_fg.g || sp.fg.b != last_fg.b || sp.bg.r != last_bg.r ||
              sp.bg.g != last_bg.g || sp.bg.b != last_bg.b) {
            emit_style(sp);
          }
          out += ' ';
          last_y = y;
          last_x = x;
        }
        continue;
      }
      if (y != last_y || x != last_x + 1) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH", y + 1, x + 1);
        out += buf;
      }
      if (!have || c.reverse != last_rev || c.bold != last_bold || c.fg.r != last_fg.r ||
          c.fg.g != last_fg.g || c.fg.b != last_fg.b || c.bg.r != last_bg.r ||
          c.bg.g != last_bg.g || c.bg.b != last_bg.b) {
        emit_style(c);
      }
      char enc[4];
      size_t n = utf8_encode(c.ch ? c.ch : U' ', enc);
      out.append(enc, n);
      int w = rune_width(c.ch ? c.ch : U' ');
      if (w < 1) w = 1;
      last_y = y;
      last_x = x + w - 1;
    }
  }
  out += sgr_reset();
  if (cursor_on_) {
    char buf[32];
    int y = cy_;
    int x = cx_;
    if (y < 0) y = 0;
    if (x < 0) x = 0;
    if (y >= rows_) y = rows_ - 1;
    if (x >= cols_) x = cols_ - 1;
    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH", y + 1, x + 1);
    out += buf;
    out += "\x1b[?25h";
  }
  write_all(out.data(), out.size());
  prev_ = cur_;
  first_ = false;
}

bool Term::last_mouse(Mouse* out) const {
  if (!have_mouse_ || !out) return false;
  *out = mouse_;
  return true;
}

int Term::decode_mouse() {
  // CSI < btn ; x ; y M/m  — swallow the whole report even if parse fails.
  char buf[64];
  size_t n = 0;
  pollfd p{STDIN_FILENO, POLLIN, 0};
  char end = 0;
  while (n + 1 < sizeof(buf)) {
    int pr;
    do {
      pr = poll(&p, 1, 50);
    } while (pr < 0 && errno == EINTR);
    if (pr <= 0) break;
    ssize_t r = ::read(STDIN_FILENO, buf + n, 1);
    if (r <= 0) break;
    char c = buf[n++];
    if (c == 'M' || c == 'm') {
      end = c;
      break;
    }
  }
  buf[n] = 0;
  if (!end) return kKeyMouse;
  int btn = 0, x = 0, y = 0;
  if (std::sscanf(buf, "%d;%d;%d", &btn, &x, &y) != 3) return kKeyMouse;
  mouse_.press = end == 'M';
  mouse_.motion = (btn & 32) != 0;
  mouse_.shift = (btn & 4) != 0;
  mouse_.button = btn & ~(32 | 16 | 8 | 4);
  mouse_.x = x - 1;
  mouse_.y = y - 1;
  have_mouse_ = true;
  return kKeyMouse;
}

static int arrow_key(char c) {
  switch (c) {
    case 'A':
      return Term::kKeyUp;
    case 'B':
      return Term::kKeyDown;
    case 'C':
      return Term::kKeyRight;
    case 'D':
      return Term::kKeyLeft;
    case 'H':
      return Term::kKeyHome;
    case 'F':
      return Term::kKeyEnd;
    default:
      return 0;
  }
}

int Term::decode_escape() {
  char buf[8];
  pollfd p{STDIN_FILENO, POLLIN, 0};
  if (poll(&p, 1, 25) <= 0) return kKeyEsc;
  ssize_t n = ::read(STDIN_FILENO, buf, 1);
  if (n <= 0) return kKeyEsc;
  // SS3: ESC O A  (application cursor keys)
  if (buf[0] == 'O') {
    if (poll(&p, 1, 25) <= 0) return kKeyEsc;
    n = ::read(STDIN_FILENO, buf, 1);
    if (n <= 0) return kKeyEsc;
    int k = arrow_key(buf[0]);
    if (k) return k;
    unread_ = static_cast<unsigned char>(buf[0]);
    have_unread_ = true;
    return kKeyEsc;
  }
  // A lone Esc followed by a real key (e.g. Esc then ':') must not eat that key.
  if (buf[0] != '[') {
    unread_ = static_cast<unsigned char>(buf[0]);
    have_unread_ = true;
    return kKeyEsc;
  }
  if (poll(&p, 1, 25) <= 0) return kKeyEsc;
  n = ::read(STDIN_FILENO, buf, 1);
  if (n <= 0) return kKeyEsc;
  if (buf[0] == '<') return decode_mouse();
  // X10 mouse (no SGR 1006): ESC [ M Cb Cx Cy
  if (buf[0] == 'M') {
    char raw[3];
    size_t got = 0;
    while (got < 3) {
      if (poll(&p, 1, 50) <= 0) break;
      n = ::read(STDIN_FILENO, raw + got, 1);
      if (n <= 0) break;
      ++got;
    }
    if (got == 3) {
      int cb = static_cast<unsigned char>(raw[0]) - 32;
      mouse_.press = (cb & 3) != 3;
      mouse_.motion = (cb & 32) != 0;
      mouse_.shift = (cb & 4) != 0;
      mouse_.button = cb & ~(32 | 16 | 8 | 4);
      if ((cb & 3) == 3) mouse_.button = 3;
      mouse_.x = static_cast<unsigned char>(raw[1]) - 33;
      mouse_.y = static_cast<unsigned char>(raw[2]) - 33;
      have_mouse_ = true;
      return kKeyMouse;
    }
    return kKeyMouse;
  }
  int k = arrow_key(buf[0]);
  if (k) return k;
  // CSI 1;5A  / 1A / 5A  (modifiers or numeric prefix before the letter)
  if ((buf[0] >= '0' && buf[0] <= '9') || buf[0] == ';') {
    char rest[16];
    size_t rn = 0;
    rest[rn++] = buf[0];
    while (rn + 1 < sizeof(rest)) {
      if (poll(&p, 1, 25) <= 0) break;
      n = ::read(STDIN_FILENO, rest + rn, 1);
      if (n <= 0) break;
      char c = rest[rn++];
      int ak = arrow_key(c);
      if (ak) return ak;
      if (c == '~') {
        if (rest[0] == '3') return kKeyDel;
        if (rest[0] == '5') return kKeyPgUp;
        if (rest[0] == '6') return kKeyPgDn;
        if (rn >= 2 && rest[0] == '2' && rest[1] == '0' && rest[2] == '0')
          return read_bracketed_paste();
        return kKeyEsc;
      }
      if (c >= 0x40 && c <= 0x7e) return kKeyEsc;
    }
    return kKeyEsc;
  }
  switch (buf[0]) {
    case '3': {
      char tilde;
      if (poll(&p, 1, 25) > 0 && ::read(STDIN_FILENO, &tilde, 1) == 1 && tilde == '~')
        return kKeyDel;
      return kKeyEsc;
    }
    case '5': {
      char tilde;
      if (poll(&p, 1, 25) > 0 && ::read(STDIN_FILENO, &tilde, 1) == 1 && tilde == '~')
        return kKeyPgUp;
      return kKeyEsc;
    }
    case '6': {
      char tilde;
      if (poll(&p, 1, 25) > 0 && ::read(STDIN_FILENO, &tilde, 1) == 1 && tilde == '~')
        return kKeyPgDn;
      return kKeyEsc;
    }
    default:
      return kKeyEsc;
  }
}

int Term::read_bracketed_paste() {
  paste_.clear();
  for (;;) {
    int c = read_byte(2000);
    if (c < 0) break;
    paste_.push_back(static_cast<char>(c));
    if (paste_.size() > 1u << 20) break;
    if (paste_.size() >= 6 && paste_.compare(paste_.size() - 6, 6, "\x1b[201~") == 0) {
      paste_.resize(paste_.size() - 6);
      break;
    }
  }
  for (char& c : paste_) {
    if (c == '\r') c = '\n';
  }
  return kKeyPaste;
}

int Term::read_key(int timeout_ms) {
  if (have_unread_) {
    have_unread_ = false;
    return unread_;
  }
  int c0 = read_byte(timeout_ms);
  if (c0 == -2) return 0;
  if (c0 < 0) return -1;
  unsigned char c = static_cast<unsigned char>(c0);
  if (c == 0x1b) return decode_escape();
  if (c == 0x7f || c == 0x08) return kKeyBackspace;
  if (c == '\n') return kKeyEnter;
  if (c < 0x80) return c;
  // UTF-8 lead
  char rest[4];
  rest[0] = static_cast<char>(c);
  int need = 0;
  if ((c >> 5) == 0x6) need = 1;
  else if ((c >> 4) == 0xe) need = 2;
  else if ((c >> 3) == 0x1e) need = 3;
  else return c;
  size_t got = 0;
  while (got < static_cast<size_t>(need)) {
    int b = read_byte(25);
    if (b < 0) break;
    rest[1 + got] = static_cast<char>(b);
    ++got;
  }
  char32_t cp;
  utf8_decode(rest, 1 + got, &cp);
  return static_cast<int>(cp);
}

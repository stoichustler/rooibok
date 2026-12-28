#include "editor.h"

#include "debug.h"
#include "utf8.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace {
constexpr int kPadV = 1;
constexpr int kPadH = 2;
constexpr int kFooter = 2;  // status + accent bar
const char kCmdPrefix[] = " > ";

struct Box {
  int y, x, w, h;
};

Box command_box(int rows, int cols) {
  Box b;
  b.h = 3;
  b.x = kPadH;
  b.w = cols - 2 * kPadH;
  if (b.w < 4) b.w = std::max(0, cols);
  b.y = rows - kPadV - kFooter - 1 - b.h;
  if (b.y < kPadV) b.y = kPadV;
  return b;
}

Box tree_box(int rows, int cols) {
  Box b;
  b.x = kPadH;
  b.w = cols - 2 * kPadH;
  if (b.w < 8) b.w = std::max(0, cols);
  int avail = rows - 2 * kPadV - kFooter;
  b.h = avail * 3 / 4;
  if (b.h < 8) b.h = std::min(avail, 8);
  if (b.h > avail) b.h = avail;
  if (b.h < 3) b.h = std::max(0, avail);
  b.y = kPadV + (avail - b.h) / 2;
  return b;
}

void clip_put(Term& term, int y, int x, int max_w, const std::string& s, Rgb fg, Rgb bg,
              bool reverse) {
  if (max_w <= 0) return;
  int dw = display_width(s, s.size());
  std::string slice = s;
  if (dw > max_w) {
    slice.resize(byte_at_width(s, max_w));
  }
  term.put_str(y, x, slice, fg, bg, reverse);
}

void draw_hline(Term& term, int y, int x, int n, char32_t ch, Rgb fg, Rgb bg) {
  for (int i = 0; i < n; ++i) term.put(y, x + i, ch, fg, bg);
}

Box find_query_box(int rows, int cols) { return command_box(rows, cols); }

void find_pair_boxes(int rows, int cols, Box* list, Box* content) {
  Box q = find_query_box(rows, cols);
  Box band;
  band.x = q.x;
  band.w = q.w;
  band.y = kPadV;
  band.h = q.y - 1 - band.y;
  if (band.h < 5) band.h = 5;

  constexpr int kGap = 1;
  int list_w = band.w / 3;
  if (list_w < 18) list_w = std::min(18, (band.w - kGap) / 2);
  if (list_w > band.w - kGap - 12) list_w = (band.w - kGap) / 2;
  if (list_w < 4) list_w = std::max(0, band.w);

  list->y = band.y;
  list->x = band.x;
  list->h = band.h;
  list->w = list_w;

  content->y = band.y;
  content->x = band.x + list_w + kGap;
  content->h = band.h;
  content->w = band.x + band.w - content->x;
  if (content->w < 0) content->w = 0;
}

void agent_boxes(int rows, int cols, Box* reply, Box* prompt) {
  int w = cols * 2 / 5;
  if (w < 24) w = std::min(24, cols - 2 * kPadH);
  if (w > cols - 16) w = cols / 2;
  int x = cols - kPadH - w;
  int y = kPadV;
  int h = rows - kPadV - kFooter - kPadV;
  if (h < 8) h = std::max(6, rows - kFooter);
  prompt->x = x;
  prompt->w = w;
  prompt->h = 3;
  prompt->y = y + h - prompt->h;
  reply->x = x;
  reply->w = w;
  reply->y = y;
  reply->h = prompt->y - 1 - y;
  if (reply->h < 3) reply->h = 3;
}

void draw_box_frame(Term& term, Box b, const char* title, Rgb border, Rgb bg) {
  if (b.w < 2 || b.h < 2) return;
  const int inner = b.w - 2;
  for (int i = 0; i < b.h; ++i) term.fill_row(b.y + i, b.x, b.w, bg);
  term.put(b.y, b.x, U'╭', border, bg);
  draw_hline(term, b.y, b.x + 1, inner, U'─', border, bg);
  term.put(b.y, b.x + b.w - 1, U'╮', border, bg);
  if (title && title[0]) {
    std::string t = title;
    for (char& ch : t) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    clip_put(term, b.y, b.x + 2, inner - 2, t, border, bg, false);
  }
  for (int i = 1; i < b.h - 1; ++i) {
    term.put(b.y + i, b.x, U'│', border, bg);
    term.put(b.y + i, b.x + b.w - 1, U'│', border, bg);
  }
  term.put(b.y + b.h - 1, b.x, U'╰', border, bg);
  draw_hline(term, b.y + b.h - 1, b.x + 1, inner, U'─', border, bg);
  term.put(b.y + b.h - 1, b.x + b.w - 1, U'╯', border, bg);
}

const char* file_icon(const std::string& path, bool is_dir, bool expanded) {
  if (is_dir) return expanded ? "" : "";
  auto sl = path.find_last_of('/');
  std::string s = sl == std::string::npos ? path : path.substr(sl + 1);
  auto d = s.rfind('.');
  std::string ext = d == std::string::npos ? "" : s.substr(d);
  if (ext == ".h" || ext == ".hh" || ext == ".hpp") return "";
  if (ext == ".c" || ext == ".cc" || ext == ".cpp" || ext == ".cxx") return "";
  if (ext == ".rs") return "";
  if (ext == ".py") return "";
  if (ext == ".go") return "";
  if (ext == ".js" || ext == ".mjs") return "";
  if (ext == ".ts") return "";
  if (ext == ".json") return "";
  if (ext == ".md") return "";
  if (ext == ".toml" || ext == ".yaml" || ext == ".yml") return "";
  if (s == "Makefile" || ext == ".mk" || s == "GNUmakefile") return "";
  if (ext == ".txt") return "󰈙";
  return "󰈙";
}

std::vector<std::string> file_slice(const std::string& path, int center_line, int n) {
  std::vector<std::string> out;
  if (n <= 0) return out;
  std::ifstream in(path, std::ios::binary);
  if (!in) return out;
  in.seekg(0, std::ios::end);
  std::streamoff sz = in.tellg();
  in.seekg(0);
  std::string raw;
  if (sz > 0) {
    raw.resize(static_cast<size_t>(sz));
    in.read(&raw[0], sz);
  }
  bool bin = false;
  size_t probe = raw.size() < 4096 ? raw.size() : 4096;
  int ctrl = 0;
  for (size_t i = 0; i < probe; ++i) {
    unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c == 0) {
      bin = true;
      break;
    }
    if (c < 0x09 || (c > 0x0d && c < 0x20)) ++ctrl;
  }
  if (!bin && probe > 0 && ctrl * 20 > static_cast<int>(probe)) bin = true;
  if (bin) {
    constexpr size_t kW = 16;
    int start = center_line > 0 ? center_line : 1;
    size_t off0 = static_cast<size_t>(start - 1) * kW;
    if (off0 > raw.size()) off0 = raw.size() / kW * kW;
    char hex[80];
    size_t shown = 0;
    for (size_t off = off0; off < raw.size() && static_cast<int>(shown) < n; off += kW) {
      size_t nb = raw.size() - off;
      if (nb > kW) nb = kW;
      int used = std::snprintf(hex, sizeof(hex), "%08zx  ", off);
      std::string row(hex, used > 0 ? static_cast<size_t>(used) : 0);
      for (size_t i = 0; i < kW; ++i) {
        if (i < nb) {
          std::snprintf(hex, sizeof(hex), "%02x ", static_cast<unsigned char>(raw[off + i]));
          row += hex;
        } else
          row += "   ";
        if (i == 7) row += ' ';
      }
      row += " |";
      for (size_t i = 0; i < nb; ++i) {
        unsigned char c = static_cast<unsigned char>(raw[off + i]);
        row += (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
      }
      row += '|';
      out.push_back(std::move(row));
      ++shown;
    }
    return out;
  }
  std::string line;
  int lineno = 0;
  int start = center_line > 0 ? std::max(1, center_line - n / 2) : 1;
  size_t i = 0;
  while (i < raw.size()) {
    if (raw[i] == '\n') {
      ++lineno;
      if (lineno >= start) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
        if (static_cast<int>(out.size()) >= n) break;
      }
      line.clear();
      ++i;
      continue;
    }
    unsigned char c = static_cast<unsigned char>(raw[i]);
    line += (c < 0x20 && c != '\t' && c != '\r') ? '.' : raw[i];
    ++i;
  }
  if (out.empty() && !line.empty()) out.push_back(line);
  return out;
}
}  // namespace

Editor::Editor(Term& term, bool splash) : term_(term), splash_(splash) {}

bool Editor::open(const std::string& path) {
  std::string p = path;
  if (p.empty()) {
    buf_.new_file("");
    return true;
  }
  if (!buf_.load(p)) {
    buf_.new_file(p);
    msg_ = "cannot open";
  }
  row_ = col_ = 0;
  curswant_ = 0;
  debug_log("open %s ft=%s lines=%zu", buf_.path().c_str(), buf_.filetype().c_str(),
            buf_.nlines());
  return true;
}

int Editor::run() {
  while (!want_quit_) {
    if (mode_ == Mode::Shell) pump_shell();
    draw();
    if (mode_ == Mode::Agent) agent_.pump();
    int timeout = (mode_ == Mode::Shell || mode_ == Mode::Agent) ? 30 : 80;
    int k = term_.read_key(timeout);
    if (k < 0) continue;  // EINTR / transient read
    if (k == 0) continue;
    if (splash_) {
      if (k == Term::kKeyMouse) continue;
      splash_ = false;
      continue;
    }
    bool keep = true;
    switch (mode_) {
      case Mode::Normal:
        keep = handle_normal(k);
        break;
      case Mode::Insert:
        keep = handle_insert(k);
        break;
      case Mode::Command:
        keep = handle_command(k);
        break;
      case Mode::Tree:
        keep = handle_tree(k);
        break;
      case Mode::TreeInput:
        keep = handle_tree_input(k);
        break;
      case Mode::Find:
        keep = handle_find(k);
        break;
      case Mode::Shell:
        keep = handle_shell(k);
        break;
      case Mode::Agent:
        keep = handle_agent(k);
        break;
      case Mode::Subst:
        keep = handle_subst(k);
        break;
    }
    if (!keep) break;
    clamp_cursor();
  }
  close_shell();
  return exit_code_;
}

void Editor::clamp_cursor() {
  if (buf_.nlines() == 0) {
    row_ = col_ = 0;
    return;
  }
  if (row_ >= buf_.nlines()) row_ = buf_.nlines() - 1;
  const std::string& ln = buf_.line(row_);
  if (col_ > ln.size()) col_ = ln.size();
  if (mode_ == Mode::Normal && col_ > 0 && col_ == ln.size()) {
    col_ = utf8_prev(ln, col_);
  }

  int inner_h = term_.rows() - 2 * kPadV - kFooter;
  if (inner_h < 1) inner_h = 1;
  if (static_cast<int>(row_) < top_) top_ = static_cast<int>(row_);
  if (static_cast<int>(row_) >= top_ + inner_h) top_ = static_cast<int>(row_) - inner_h + 1;
  if (top_ < 0) top_ = 0;

  int cx = display_width(ln, col_);
  int inner_w = text_width();
  if (inner_w < 1) inner_w = 1;
  if (cx < left_) left_ = cx;
  if (cx >= left_ + inner_w) left_ = cx - inner_w + 1;
  if (left_ < 0) left_ = 0;
}

void Editor::draw() {
  term_.clear();
  const int rows = term_.rows();
  const int cols = term_.cols();
  for (int y = 0; y < rows; ++y) term_.fill_row(y, 0, cols, kTheme.bg_base);
  if (splash_) {
    draw_splash();
    term_.present();
    return;
  }
  draw_buffer();
  draw_footer();
  draw_tree_popup();
  if (mode_ == Mode::TreeInput) draw_command_popup();
  draw_yank_toast();
  draw_find_popup();
  draw_shell_popup();
  draw_agent();
  draw_subst();
  draw_command_popup();
  place_cursor();
  term_.present();
}

void Editor::draw_splash() {
  static const char* kArt[] = {
      "█▀  █▀█ █▀█  █  █▀▄ █▀█ █ █",
      "█▄▀ █▄█ █▄█  █  █▄▀ █▄█ █▀▄",
  };
  const int rows = term_.rows();
  const int cols = term_.cols();
  int w0 = display_width(kArt[0], std::strlen(kArt[0]));
  int w1 = display_width(kArt[1], std::strlen(kArt[1]));
  int maxw = std::max(w0, w1);
  int y0 = (rows - 5) / 2;
  if (y0 < 0) y0 = 0;
  int x0 = (cols - maxw) / 2;
  if (x0 < 0) x0 = 0;
  clip_put(term_, y0, x0, cols - x0, kArt[0], kTheme.accent, kTheme.bg_base, false);
  clip_put(term_, y0 + 1, x0, cols - x0, kArt[1], kTheme.accent, kTheme.bg_base, false);
  int bar = std::min(maxw, cols - x0);
  for (int i = 0; i < bar; ++i)
    term_.put(y0 + 2, x0 + i, U'─', kTheme.gray_dim, kTheme.bg_base);
  const char* sub = "coai";
  int sw = display_width(sub, std::strlen(sub));
  clip_put(term_, y0 + 4, std::max(0, (cols - sw) / 2), cols, sub, kTheme.text_secondary,
           kTheme.bg_base, false);
  const char* hint = "any key";
  int hw = display_width(hint, std::strlen(hint));
  clip_put(term_, rows - 2, std::max(0, (cols - hw) / 2), cols, hint, kTheme.gray_dim, kTheme.bg_base,
           false);
}

int Editor::gutter_width() const {
  size_t n = buf_.nlines();
  if (n < 1) n = 1;
  int digits = 1;
  while (n >= 10) {
    n /= 10;
    ++digits;
  }
  int w = digits + 1;  // number + space
  if (w < 3) w = 3;
  return w;
}

int Editor::text_x0() const { return kPadH + gutter_width(); }

int Editor::text_width() const {
  int w = term_.cols() - text_x0() - kPadH;
  if (mode_ == Mode::Agent) {
    int aw = term_.cols() * 2 / 5;
    if (aw < 24) aw = 24;
    w = term_.cols() - text_x0() - aw - kPadH - 1;
  }
  return w < 1 ? 1 : w;
}

void Editor::draw_buffer() {
  const int rows = term_.rows();
  int inner_h = rows - 2 * kPadV - kFooter;
  int gw = gutter_width();
  int x0 = text_x0();
  int inner_w = text_width();
  if (inner_h < 1 || inner_w < 1) return;
  int y0 = kPadV;
  for (int i = 0; i < inner_h; ++i) {
    size_t r = static_cast<size_t>(top_ + i);
    int y = y0 + i;
    term_.fill_row(y, kPadH, gw, kTheme.bg_base);
    term_.fill_row(y, x0, inner_w, kTheme.bg_base);
    if (r >= buf_.nlines()) continue;
    char num[16];
    std::snprintf(num, sizeof(num), "%*zu", gw - 1, r + 1);
    Rgb nfg = (r == row_) ? kTheme.text_secondary : kTheme.gray_dim;
    term_.put_str(y, kPadH, num, nfg, kTheme.bg_base);
    const std::string& ln = buf_.line(r);
    size_t bi = byte_at_width(ln, left_);
    int cx = 0;
    while (cx < inner_w) {
      char32_t cp = U' ';
      size_t n = 1;
      bool past = bi >= ln.size();
      if (!past) {
        n = utf8_decode(ln.data() + bi, ln.size() - bi, &cp);
        if (!n) break;
      }
      int rw = past ? 1 : rune_width(cp);
      if (rw <= 0) {
        bi += n;
        continue;
      }
      if (cx + rw > inner_w) break;
      bool hi = !past && sel_covers(r, bi);
      Rgb bg = hi ? kTheme.bg_light : kTheme.bg_base;
      Rgb fg = past ? kTheme.text_primary : syn_color(buf_.syn_at(r, bi));
      term_.put(y, x0 + cx, past ? U' ' : cp, fg, bg);
      if (rw == 2) term_.put(y, x0 + cx + 1, 0, fg, bg);
      cx += rw;
      if (past) break;
      bi += n;
    }
  }
}

void Editor::draw_footer() {
  const int cols = term_.cols();
  const int y = term_.rows() - kPadV - kFooter;
  if (y < 0) return;
  term_.fill_row(y, 0, cols, kTheme.bg_dark);

  const char* m = "NORMAL";
  if (mode_ == Mode::Insert) m = "INSERT";
  else if (mode_ == Mode::Find)
    m = finder_.mode() == Finder::Mode::Files ? "FILES" : "WORDS";
  else if (mode_ == Mode::Shell)
    m = "TERM";
  else if (mode_ == Mode::Agent)
    m = "AGENT";
  char left[512];
  int line1 = static_cast<int>(row_) + 1;
  int col1 = display_width(buf_.line(row_), col_) + 1;
  if (!buf_.path().empty() && !buf_.filetype().empty()) {
    std::snprintf(left, sizeof(left), " %s%s  %s  [%s]  %d:%d", m, buf_.dirty() ? " +" : "",
                  buf_.path().c_str(), buf_.filetype().c_str(), line1, col1);
  } else if (!buf_.path().empty()) {
    std::snprintf(left, sizeof(left), " %s%s  %s  %d:%d", m, buf_.dirty() ? " +" : "",
                  buf_.path().c_str(), line1, col1);
  } else {
    std::snprintf(left, sizeof(left), " %s%s  %d:%d", m, buf_.dirty() ? " +" : "", line1, col1);
  }

  std::string right;
  if (!msg_.empty() && mode_ != Mode::Command && mode_ != Mode::Find) {
    right = " " + msg_ + " ";
  } else {
    time_t now = time(nullptr);
    struct tm tm {};
    localtime_r(&now, &tm);
    char clk[16];
    std::strftime(clk, sizeof(clk), "%H:%M:%S", &tm);
    right = std::string(" ") + clk + " ";
  }
  term_.put_str(y, kPadH, left, kTheme.text_secondary, kTheme.bg_dark);
  int rw = display_width(right, right.size());
  int rx = cols - kPadH - rw;
  if (rx < kPadH) rx = kPadH;
  term_.put_str(y, rx, right, kTheme.text_secondary, kTheme.bg_dark);

  int by = y + 1;
  if (by >= term_.rows()) return;
  term_.fill_row(by, 0, cols, kTheme.bg_dark);
  timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  int phase = static_cast<int>((ts.tv_sec * 1000 + ts.tv_nsec / 1000000) / 40);
  constexpr int kWave = 16;
  int x0 = kPadH;
  int x1 = cols - kPadH;
  if (x1 <= x0) return;
  for (int x = x0; x < x1; ++x) {
    int d = (x - phase) % kWave;
    if (d < 0) d += kWave;
    Rgb c = kTheme.gray_dim;
    if (d == 0) c = kTheme.accent;
    else if (d == 1 || d == kWave - 1) c = kTheme.text_secondary;
    term_.put(by, x, U'─', c, kTheme.bg_dark);
  }
}

void Editor::draw_command_popup() {
  if (mode_ != Mode::Command && mode_ != Mode::TreeInput) return;
  Box b = command_box(term_.rows(), term_.cols());
  if (b.w < 4 || b.y + 2 >= term_.rows()) return;

  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  const Rgb fg = kTheme.text_primary;
  const int inner = b.w - 2;

  for (int i = 0; i < b.h; ++i) term_.fill_row(b.y + i, b.x, b.w, bg);

  term_.put(b.y, b.x, U'╭', border, bg);
  draw_hline(term_, b.y, b.x + 1, inner, U'─', border, bg);
  term_.put(b.y, b.x + b.w - 1, U'╮', border, bg);

  term_.put(b.y + 1, b.x, U'│', border, bg);
  term_.put(b.y + 1, b.x + b.w - 1, U'│', border, bg);

  std::string inner_s = std::string(kCmdPrefix);
  if (mode_ == Mode::TreeInput) {
    inner_s += tree_rename_ ? "rename  " : "add  ";
    inner_s += tree_input_;
  } else {
    inner_s += cmd_;
  }
  int dw = display_width(inner_s, inner_s.size());
  if (dw > inner) {
    size_t start = byte_at_width(inner_s, dw - inner);
    inner_s = inner_s.substr(start);
    inner_s.resize(byte_at_width(inner_s, inner));
  }
  term_.put_str(b.y + 1, b.x + 1, inner_s, fg, bg);

  term_.put(b.y + 2, b.x, U'╰', border, bg);
  draw_hline(term_, b.y + 2, b.x + 1, inner, U'─', border, bg);
  term_.put(b.y + 2, b.x + b.w - 1, U'╯', border, bg);
}

void Editor::draw_tree_popup() {
  if (mode_ != Mode::Tree) return;
  Box b = tree_box(term_.rows(), term_.cols());
  if (b.w < 6 || b.h < 4) return;

  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  constexpr int kTreePad = 2;  // extra left gutter inside the box
  const int inner_w = b.w - 2 - kTreePad;
  const int inner_h = b.h - 3;
  const int tx = b.x + 1 + kTreePad;

  for (int i = 0; i < b.h; ++i) term_.fill_row(b.y + i, b.x, b.w, bg);
  draw_box_frame(term_, b, nullptr, border, bg);

  std::string root = tree_.root();
  auto sl = root.find_last_of('/');
  std::string leaf = sl == std::string::npos ? root : root.substr(sl + 1);
  std::string title = " FILESYSTEM  " + leaf + " ";
  clip_put(term_, b.y, tx, inner_w, title, kTheme.accent, bg, false);
  clip_put(term_, b.y + 1, tx, inner_w, root, kTheme.gray_dim, bg, false);

  if (tree_sel_ < static_cast<size_t>(tree_top_)) tree_top_ = static_cast<int>(tree_sel_);
  if (static_cast<int>(tree_sel_) >= tree_top_ + inner_h)
    tree_top_ = static_cast<int>(tree_sel_) - inner_h + 1;
  if (tree_top_ < 0) tree_top_ = 0;

  auto icon_for = [](const TreeNode* n) { return file_icon(n->path, n->is_dir, n->expanded); };

  for (int i = 0; i < inner_h; ++i) {
    size_t idx = static_cast<size_t>(tree_top_ + i);
    int y = b.y + 2 + i;
    bool sel = idx == tree_sel_ && idx < tree_.size();
    Rgb row_bg = sel ? kTheme.bg_light : bg;
    if (sel) term_.fill_row(y, tx, inner_w, row_bg);
    if (idx >= tree_.size()) continue;
    const TreeRow& r = tree_.row(idx);
    std::string line;
    for (int d = 0; d < r.depth; ++d) {
      bool last_here = (r.last_mask & (1u << d)) != 0;
      if (d + 1 == r.depth) line += last_here ? "└ " : "│ ";
      else line += last_here ? "  " : "│ ";
    }
    line += icon_for(r.node);
    line += " ";
    line += r.node->name;
    bool current = !buf_.path().empty() && buf_.path() == r.node->path;
    if (current) line += "  ●";
    if (tree_left_ > 0) {
      size_t skip = byte_at_width(line, tree_left_);
      line = line.substr(skip);
    }
    bool hidden = !r.node->name.empty() && r.node->name[0] == '.';
    Rgb name_fg = sel ? kTheme.text_primary : hidden ? kTheme.gray_dim
                  : r.node->is_dir                   ? kTheme.accent
                                                     : kTheme.text_secondary;
    clip_put(term_, y, tx, inner_w, line, name_fg, row_bg, false);
  }
}

void Editor::draw_yank_toast() {
  if (yank_toast_.empty()) return;
  Box tree = tree_box(term_.rows(), term_.cols());
  if (tree.w < 4) return;
  std::string line = " COPIED  " + yank_toast_;
  int inner = tree.w - 2;
  if (inner < 1) return;
  if (display_width(line, line.size()) > inner) line.resize(byte_at_width(line, inner));
  Box b;
  b.h = 3;
  b.w = tree.w;
  b.x = tree.x;
  b.y = tree.y - b.h;
  if (b.y < 0) b.y = 0;
  draw_box_frame(term_, b, nullptr, kTheme.accent, kTheme.bg_dark);
  clip_put(term_, b.y + 1, b.x + 1, inner, line, kTheme.text_primary, kTheme.bg_dark, false);
}

void Editor::draw_find_popup() {
  if (mode_ != Mode::Find) return;
  const int rows = term_.rows();
  const int cols = term_.cols();
  Box list, content, query;
  find_pair_boxes(rows, cols, &list, &content);
  query = find_query_box(rows, cols);
  if (query.w < 4) return;

  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  const Rgb fg = kTheme.text_primary;

  constexpr int kPad = 2;
  if (list.h >= 3 && list.w >= 6) {
    const char* list_title = finder_.mode() == Finder::Mode::Files ? " FILES " : " MATCHES ";
    draw_box_frame(term_, list, list_title, border, bg);
    const int tx = list.x + 1 + kPad;
    const int inner_w = list.w - 2 - kPad;
    const int list_h = list.h - 2;
    if (find_sel_ < static_cast<size_t>(find_top_)) find_top_ = static_cast<int>(find_sel_);
    if (static_cast<int>(find_sel_) >= find_top_ + list_h)
      find_top_ = static_cast<int>(find_sel_) - list_h + 1;
    if (find_top_ < 0) find_top_ = 0;
    for (int i = 0; i < list_h; ++i) {
      size_t idx = static_cast<size_t>(find_top_ + i);
      int y = list.y + 1 + i;
      bool sel = idx == find_sel_ && idx < finder_.size();
      Rgb row_bg = sel ? kTheme.bg_light : bg;
      if (sel && inner_w > 0) term_.fill_row(y, tx, inner_w, row_bg);
      if (idx >= finder_.size()) continue;
      const FindHit& h = finder_.hit(idx);
      std::string line = std::string(file_icon(h.path, false, false)) + " " + h.label;
      bool hidden = false;
      auto sl = h.label.find_last_of('/');
      std::string base = sl == std::string::npos ? h.label : h.label.substr(sl + 1);
      if (!base.empty() && base[0] == '.') hidden = true;
      Rgb row_fg = sel ? kTheme.text_primary : hidden ? kTheme.gray_dim : kTheme.text_secondary;
      clip_put(term_, y, tx, inner_w, line, row_fg, row_bg, false);
    }
  }

  if (content.h >= 3 && content.w >= 6) {
    draw_box_frame(term_, content, " PREVIEW ", border, bg);
    const int tx = content.x + 1 + kPad;
    const int inner_w = content.w - 2 - kPad;
    const int inner_h = content.h - 2;
    if (!finder_.empty() && find_sel_ < finder_.size() && inner_w > 0) {
      const FindHit& h = finder_.hit(find_sel_);
      auto lines = file_slice(h.path, h.line > 0 ? h.line : 1, inner_h);
      int start = h.line > 0 ? std::max(1, h.line - inner_h / 2) : 1;
      for (int i = 0; i < inner_h && i < static_cast<int>(lines.size()); ++i) {
        int lineno = start + i;
        bool here = h.line > 0 && lineno == h.line;
        Rgb row_bg = here ? kTheme.bg_light : bg;
        Rgb row_fg = here ? kTheme.text_primary : kTheme.text_secondary;
        if (here) term_.fill_row(content.y + 1 + i, tx, inner_w, row_bg);
        clip_put(term_, content.y + 1 + i, tx, inner_w, lines[static_cast<size_t>(i)], row_fg, row_bg,
                 false);
      }
    }
  }

  draw_box_frame(term_, query, nullptr, border, bg);
  std::string inner_s = std::string(kCmdPrefix) + finder_.query();
  if (finder_.empty() && !finder_.query().empty()) inner_s += "  (no match)";
  int inner = query.w - 2 - kPad;
  if (inner < 1) inner = query.w - 2;
  int dw = display_width(inner_s, inner_s.size());
  if (dw > inner) {
    size_t start = byte_at_width(inner_s, dw - inner);
    inner_s = inner_s.substr(start);
    inner_s.resize(byte_at_width(inner_s, inner));
  }
  term_.put_str(query.y + 1, query.x + 1 + kPad, inner_s, fg, bg);
}

void Editor::draw_shell_popup() {
  if (mode_ != Mode::Shell) return;
  Box b = tree_box(term_.rows(), term_.cols());
  if (b.w < 8 || b.h < 5) return;
  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  draw_box_frame(term_, b, " TERM ", border, bg);
  constexpr int kTermPad = 2;
  int inner_w = b.w - 2 - kTermPad;
  int inner_h = b.h - 2;
  if (inner_w < 8) inner_w = std::max(1, b.w - 2);
  if (shell_.rows() != inner_h || shell_.cols() != inner_w) shell_.resize(inner_h, inner_w);
  int tx = b.x + 1 + kTermPad;
  for (int y = 0; y < inner_h; ++y) {
    for (int x = 0; x < inner_w; ++x) {
      const Shell::Cell& c = shell_.at(y, x);
      term_.put(b.y + 1 + y, tx + x, c.ch ? c.ch : U' ', c.fg, c.bg);
    }
  }
}

void Editor::open_shell() {
  space_pending_ = false;
  Box b = tree_box(term_.rows(), term_.cols());
  int inner_w = std::max(8, b.w - 4);
  int inner_h = std::max(4, b.h - 2);
  if (!shell_.start(inner_h, inner_w)) {
    msg_ = "cannot start shell";
    return;
  }
  term_.mouse_tracking(false);
  mode_ = Mode::Shell;
}

void Editor::close_shell() {
  if (shell_.alive()) shell_.stop();
  if (mode_ == Mode::Shell) {
    term_.mouse_tracking(true);
    mode_ = Mode::Normal;
  }
}

void Editor::pump_shell() {
  if (!shell_.alive()) {
    close_shell();
    return;
  }
  char buf[4096];
  for (;;) {
    ssize_t n = ::read(shell_.fd(), buf, sizeof(buf));
    if (n > 0) {
      shell_.feed(buf, static_cast<size_t>(n));
      continue;
    }
    if (n == 0) {
      close_shell();
      return;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
    close_shell();
    return;
  }
}

std::vector<std::string> Editor::wrap_text(const std::string& s, int width) const {
  std::vector<std::string> out;
  if (width < 1) width = 1;
  std::string cur;
  auto flush = [&]() {
    while (!cur.empty() && cur.back() == ' ') cur.pop_back();
    out.push_back(cur);
    cur.clear();
  };
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '\n') {
      flush();
      ++i;
      continue;
    }
    char32_t cp;
    size_t n = utf8_decode(s.data() + i, s.size() - i, &cp);
    if (!n) break;
    int rw = rune_width(cp);
    if (rw <= 0) {
      i += n;
      continue;
    }
    int cw = display_width(cur, cur.size());
    if (cw + rw > width && !cur.empty()) {
      flush();
      if (cp == U' ') {
        i += n;
        continue;
      }
    }
    cur.append(s.data() + i, n);
    i += n;
  }
  if (!cur.empty() || out.empty()) flush();
  return out;
}

void Editor::draw_agent() {
  if (mode_ != Mode::Agent) return;
  Box reply, prompt;
  agent_boxes(term_.rows(), term_.cols(), &reply, &prompt);
  if (reply.w < 10 || reply.h < 3) return;
  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  draw_box_frame(term_, reply, " RESPOND ", border, bg);
  draw_box_frame(term_, prompt, nullptr, border, bg);

  const int inner_w = reply.w - 2;
  const int reply_h = reply.h - 2;
  int reply_y = reply.y + 1;
  const int tx = reply.x + 2;  // same column as title " respond "
  const int wrap_w = inner_w > 4 ? inner_w - 4 : (inner_w > 1 ? inner_w - 1 : 1);

  std::vector<std::string> lines;
  std::vector<Rgb> cols;
  for (const auto& t : agent_.turns()) {
    Rgb c = t.user ? kTheme.text_secondary : kTheme.text_primary;
    if (t.user) {
      auto wrapped = wrap_text(t.text, wrap_w > 2 ? wrap_w - 2 : wrap_w);
      std::string first = wrapped.empty() ? std::string() : wrapped[0];
      lines.push_back("> " + first);
      cols.push_back(kTheme.accent);
      for (size_t i = 1; i < wrapped.size(); ++i) {
        lines.push_back("  " + wrapped[i]);
        cols.push_back(c);
      }
    } else {
      auto wrapped = wrap_text(t.text, wrap_w);
      for (auto& w : wrapped) {
        lines.push_back("│ " + w);
        cols.push_back(c);
      }
    }
    lines.emplace_back();
    cols.push_back(c);
  }
  int max_top = static_cast<int>(lines.size()) - reply_h;
  if (max_top < 0) max_top = 0;
  int top = agent_.scroll();
  if (agent_.busy()) top = max_top;
  if (top < 0) top = 0;
  if (top > max_top) top = max_top;

  int a = agent_sel_a_, bb = agent_sel_b_;
  if (a > bb) std::swap(a, bb);
  for (int i = 0; i < reply_h; ++i) {
    int li = top + i;
    int y = reply_y + i;
    bool hi = a >= 0 && li >= a && li <= bb;
    Rgb row_bg = hi ? kTheme.bg_light : bg;
    if (hi) term_.fill_row(y, reply.x + 1, inner_w, row_bg);
    if (li < 0 || li >= static_cast<int>(lines.size())) continue;
    clip_put(term_, y, tx, inner_w - 1, lines[static_cast<size_t>(li)],
             cols[static_cast<size_t>(li)], row_bg, false);
  }

  std::string q = std::string(kCmdPrefix) + agent_.draft();
  if (agent_.busy()) q = std::string(kCmdPrefix) + "(streaming)";
  else if (!agent_.error().empty() && agent_.draft().empty())
    q = std::string(kCmdPrefix) + agent_.error();
  clip_put(term_, prompt.y + 1, prompt.x + 1, prompt.w - 2, q, kTheme.text_primary, bg, false);
}

void Editor::open_agent() {
  space_pending_ = false;
  agent_sel_a_ = agent_sel_b_ = -1;
  mode_ = Mode::Agent;
}

void Editor::send_agent() {
  if (agent_.busy()) return;
  std::string q = agent_.draft();
  if (q.empty()) return;
  agent_.draft().clear();
  std::string ctx;
  if (!buf_.path().empty()) ctx += "file: " + buf_.path() + "\n";
  int from = static_cast<int>(row_) > 40 ? static_cast<int>(row_) - 40 : 0;
  int to = static_cast<int>(row_) + 40;
  if (to > static_cast<int>(buf_.nlines())) to = static_cast<int>(buf_.nlines());
  for (int i = from; i < to; ++i) {
    ctx += buf_.line(static_cast<size_t>(i));
    ctx += '\n';
    if (ctx.size() > 8000) break;
  }
  agent_.send(q, ctx);
}

bool Editor::handle_agent_mouse() {
  Term::Mouse m;
  if (!term_.last_mouse(&m)) return true;
  Box reply, prompt;
  agent_boxes(term_.rows(), term_.cols(), &reply, &prompt);
  const int reply_h = reply.h - 2;
  int reply_y = reply.y + 1;
  bool in = m.x > reply.x && m.x < reply.x + reply.w - 1 && m.y >= reply_y && m.y < reply_y + reply_h;
  if (m.button == 64) {
    agent_.scroll_by(-1, reply_h);
    return true;
  }
  if (m.button == 65) {
    agent_.scroll_by(1, reply_h);
    return true;
  }
  if (m.button != 0) return true;
  if (!in && !agent_drag_) return true;
  int li = agent_.scroll() + (m.y - reply_y);
  if (m.press && !m.motion) {
    agent_sel_a_ = agent_sel_b_ = li;
    agent_drag_ = true;
    return true;
  }
  if (m.motion && agent_drag_) {
    agent_sel_b_ = li;
    return true;
  }
  if (!m.press && agent_drag_) {
    agent_drag_ = false;
    int a = agent_sel_a_, bb = agent_sel_b_;
    if (a > bb) std::swap(a, bb);
    std::string copied;
    std::vector<std::string> lines;
    for (const auto& t : agent_.turns()) {
      int ww = reply.w - 6;
      if (ww < 1) ww = 1;
      auto w = wrap_text(t.text, ww);
      if (t.user) {
        std::string first = w.empty() ? std::string() : w[0];
        lines.push_back("> " + first);
        for (size_t i = 1; i < w.size(); ++i) lines.push_back("  " + w[i]);
      } else {
        for (auto& x : w) lines.push_back("│ " + x);
      }
      lines.emplace_back();
    }
    for (int i = a; i <= bb; ++i) {
      if (i < 0 || i >= static_cast<int>(lines.size())) continue;
      copied += lines[static_cast<size_t>(i)];
      copied += '\n';
    }
    if (!copied.empty()) term_.copy_clipboard(copied);
  }
  return true;
}

bool Editor::handle_agent(int k) {
  if (k == Term::kKeyMouse) return handle_agent_mouse();
  if (k == Term::kKeyEsc) {
    if (agent_.busy()) agent_.abort();
    mode_ = Mode::Normal;
    return true;
  }
  if (k == Term::kKeyPgUp) {
    agent_.scroll_by(-8, 8);
    return true;
  }
  if (k == Term::kKeyPgDn) {
    agent_.scroll_by(8, 8);
    return true;
  }
  if (agent_.busy()) return true;
  if (k == Term::kKeyEnter) {
    send_agent();
    return true;
  }
  if (k == Term::kKeyBackspace) {
    std::string& d = agent_.draft();
    if (!d.empty()) d.resize(utf8_prev(d, d.size()));
    return true;
  }
  if (k >= 32 && k < 0x1000) {
    char enc[4];
    size_t n = utf8_encode(static_cast<char32_t>(k), enc);
    agent_.draft().append(enc, n);
  }
  return true;
}

bool Editor::handle_shell(int k) {
  if (!shell_.alive()) {
    close_shell();
    return true;
  }
  if (k == Term::kKeyMouse) return true;
  shell_.write_key(k);
  pump_shell();
  return true;
}

void Editor::place_cursor() {
  int y = kPadV + static_cast<int>(row_) - top_;
  int x = text_x0() + display_width(buf_.line(row_), col_) - left_;
  if (mode_ == Mode::Shell) {
    Box b = tree_box(term_.rows(), term_.cols());
    if (shell_.scroll() == 0) {
      y = b.y + 1 + shell_.cy();
      x = b.x + 1 + 2 + shell_.cx();
    } else {
      y = b.y + b.h - 1;
      x = b.x + 1;
    }
  } else if (mode_ == Mode::Agent) {
    Box reply, prompt;
    agent_boxes(term_.rows(), term_.cols(), &reply, &prompt);
    y = prompt.y + 1;
    int dw = display_width(kCmdPrefix, sizeof(kCmdPrefix) - 1) +
             display_width(agent_.draft(), agent_.draft().size());
    int inner = prompt.w - 2;
    if (dw >= inner) dw = inner > 0 ? inner - 1 : 0;
    x = prompt.x + 1 + dw;
  } else if (mode_ == Mode::Find) {
    Box b = find_query_box(term_.rows(), term_.cols());
    constexpr int kPad = 2;
    int inner = b.w - 2 - kPad;
    int dw = display_width(kCmdPrefix, sizeof(kCmdPrefix) - 1) +
             display_width(finder_.query(), finder_.query().size());
    int cx = dw;
    if (cx >= inner) cx = inner > 0 ? inner - 1 : 0;
    y = b.y + 1;
    x = b.x + 1 + kPad + cx;
  } else if (mode_ == Mode::Tree) {
    Box b = tree_box(term_.rows(), term_.cols());
    y = b.y + 2 + static_cast<int>(tree_sel_) - tree_top_;
    x = b.x + 1 + 2;
  } else if (mode_ == Mode::Command || mode_ == Mode::TreeInput) {
    Box b = command_box(term_.rows(), term_.cols());
    int inner = b.w - 2;
    std::string shown = cmd_;
    if (mode_ == Mode::TreeInput) {
      shown = std::string(tree_rename_ ? "rename  " : "add  ") + tree_input_;
    }
    int dw = display_width(kCmdPrefix, sizeof(kCmdPrefix) - 1) + display_width(shown, shown.size());
    int cx = dw;
    if (cx >= inner) cx = inner > 0 ? inner - 1 : 0;
    y = b.y + 1;
    x = b.x + 1 + cx;
  }
  term_.cursor(y, x);
}

void Editor::open_find(Finder::Mode mode) {
  space_pending_ = false;
  finder_.open("", mode);
  find_sel_ = 0;
  find_top_ = 0;
  mode_ = Mode::Find;
}

void Editor::open_find_buffer() {
  space_pending_ = false;
  finder_.open_buffer(buf_.path(), buf_.lines());
  find_sel_ = 0;
  find_top_ = 0;
  mode_ = Mode::Find;
}

bool Editor::open_find_hit() {
  if (finder_.empty() || find_sel_ >= finder_.size()) return true;
  const FindHit& h = finder_.hit(find_sel_);
  bool same = !buf_.path().empty() && buf_.path() == h.path;
  if (!same && buf_.dirty()) {
    msg_ = "no write since last change";
    mode_ = Mode::Normal;
    return true;
  }
  if (!same) {
    if (!open(h.path)) msg_ = "cannot open";
    top_ = left_ = 0;
  }
  if (h.line > 0) {
    row_ = static_cast<size_t>(h.line - 1);
    col_ = static_cast<size_t>(h.col);
  } else {
    row_ = col_ = 0;
  }
  set_curswant();
  mode_ = Mode::Normal;
  return true;
}

bool Editor::handle_find(int k) {
  if (k == Term::kKeyMouse) return true;
  if (k == Term::kKeyEsc) {
    mode_ = Mode::Normal;
    return true;
  }
  if (k == Term::kKeyEnter) return open_find_hit();
  if (k == Term::kKeyDown || k == Term::kKeyCtrlN) {
    if (!finder_.empty() && find_sel_ + 1 < finder_.size()) ++find_sel_;
    return true;
  }
  if (k == Term::kKeyUp || k == Term::kKeyCtrlP) {
    if (find_sel_ > 0) --find_sel_;
    return true;
  }
  if (k == Term::kKeyBackspace) {
    std::string q = finder_.query();
    if (!q.empty()) {
      q.resize(utf8_prev(q, q.size()));
      finder_.set_query(q);
      find_sel_ = 0;
      find_top_ = 0;
    }
    return true;
  }
  if (k >= 32 && k < 0x110000 && k != 0x7f && k < 0x1000) {
    std::string q = finder_.query();
    char enc[4];
    size_t n = utf8_encode(static_cast<char32_t>(k), enc);
    q.append(enc, n);
    finder_.set_query(q);
    find_sel_ = 0;
    find_top_ = 0;
    return true;
  }
  return true;
}

void Editor::open_tree() {
  tree_.open_cwd();
  tree_sel_ = 0;
  tree_top_ = 0;
  tree_left_ = 0;
  tree_yank_pending_ = false;
  tree_drag_ = false;
  yank_toast_.clear();
  mode_ = Mode::Tree;
  space_pending_ = false;
}

std::string rel_from_root(const std::string& root, const std::string& path) {
  if (path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
      path[root.size()] == '/') {
    return path.substr(root.size() + 1);
  }
  if (path == root) return ".";
  return path;
}

bool Editor::yank_tree_path(bool absolute) {
  if (tree_.empty() || tree_sel_ >= tree_.size()) {
    msg_ = "nothing to yank";
    return true;
  }
  const TreeNode* n = tree_.row(tree_sel_).node;
  std::string s = absolute ? n->path : rel_from_root(tree_.root(), n->path);
  term_.copy_clipboard(s);
  yank_toast_ = s;
  msg_.clear();
  return true;
}

bool Editor::handle_tree_mouse() {
  Term::Mouse m;
  if (!term_.last_mouse(&m)) return true;
  Box b = tree_box(term_.rows(), term_.cols());
  int inner_h = b.h - 3;
  int inner_w = b.w - 2;
  bool in = m.x > b.x && m.x < b.x + b.w - 1 && m.y > b.y + 1 && m.y < b.y + b.h - 1;
  if (m.button == 64) {  // wheel up
    if (m.shift) {
      if (tree_left_ > 0) --tree_left_;
    } else if (tree_sel_ > 0) {
      --tree_sel_;
    }
    return true;
  }
  if (m.button == 65) {  // wheel down
    if (m.shift) {
      ++tree_left_;
    } else if (!tree_.empty() && tree_sel_ + 1 < tree_.size()) {
      ++tree_sel_;
    }
    return true;
  }
  if (m.button != 0) return true;
  if (!in && !tree_drag_) return true;
  if (m.press && !m.motion) {
    int row = m.y - (b.y + 2);
    if (row >= 0 && row < inner_h) {
      size_t idx = static_cast<size_t>(tree_top_ + row);
      if (idx < tree_.size()) tree_sel_ = idx;
    }
    tree_drag_ = true;
    tree_drag_x_ = m.x;
    tree_drag_left_ = tree_left_;
    (void)inner_w;
    return true;
  }
  if (m.motion && tree_drag_) {
    int dx = tree_drag_x_ - m.x;
    tree_left_ = tree_drag_left_ + dx;
    if (tree_left_ < 0) tree_left_ = 0;
    return true;
  }
  if (!m.press) tree_drag_ = false;
  return true;
}

bool Editor::open_tree_entry() {
  if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
  const TreeNode* n = tree_.row(tree_sel_).node;
  if (n->is_dir) {
    tree_.toggle(tree_sel_);
    if (tree_sel_ >= tree_.size() && !tree_.empty()) tree_sel_ = tree_.size() - 1;
    return true;
  }
  if (buf_.dirty()) {
    msg_ = "no write since last change";
    mode_ = Mode::Normal;
    return true;
  }
  std::string p = n->path;
  if (!open(p)) msg_ = "cannot open";
  row_ = col_ = 0;
  curswant_ = 0;
  top_ = left_ = 0;
  mode_ = Mode::Normal;
  return true;
}

bool Editor::handle_tree(int k) {
  if (k == Term::kKeyMouse) return handle_tree_mouse();
  msg_.clear();
  if (k == Term::kKeyEsc) {
    tree_yank_pending_ = false;
    yank_toast_.clear();
    mode_ = Mode::Normal;
    return true;
  }
  if (tree_yank_pending_) {
    tree_yank_pending_ = false;
    if (k == 'r' || k == 'R') return yank_tree_path(false);
    if (k == 'a' || k == 'A') return yank_tree_path(true);
    yank_toast_.clear();
    return true;
  }
  yank_toast_.clear();
  if (k == 'y') {
    tree_yank_pending_ = true;
    return true;
  }
  if (k == 'q') {
    mode_ = Mode::Normal;
    return true;
  }
  if (k == 'j' || k == Term::kKeyDown) {
    if (!tree_.empty() && tree_sel_ + 1 < tree_.size()) ++tree_sel_;
    return true;
  }
  if (k == 'k' || k == Term::kKeyUp) {
    if (tree_sel_ > 0) --tree_sel_;
    return true;
  }
  if (k == 'h' || k == Term::kKeyLeft) {
    if (tree_left_ > 0) {
      --tree_left_;
      return true;
    }
    if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
    const TreeNode* n = tree_.row(tree_sel_).node;
    if (n->is_dir && n->expanded) tree_.toggle(tree_sel_);
    return true;
  }
  if (k == 'l' || k == Term::kKeyRight) {
    if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
    const TreeNode* n = tree_.row(tree_sel_).node;
    if (n->is_dir && !n->expanded) {
      tree_.toggle(tree_sel_);
      return true;
    }
    ++tree_left_;
    return true;
  }
  if (k == Term::kKeyEnter || k == ' ') {
    return open_tree_entry();
  }
  if (k == 'a') {
    begin_tree_input(false);
    return true;
  }
  if (k == 'm') {
    begin_tree_input(true);
    return true;
  }
  return true;
}

void Editor::begin_tree_input(bool rename) {
  if (tree_.empty() || tree_sel_ >= tree_.size()) return;
  tree_rename_ = rename;
  tree_input_.clear();
  if (rename) tree_input_ = tree_.row(tree_sel_).node->name;
  mode_ = Mode::TreeInput;
}

bool Editor::commit_tree_input() {
  mode_ = Mode::Tree;
  if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
  std::string name = tree_input_;
  bool as_dir = false;
  if (!name.empty() && name.back() == '/') {
    as_dir = true;
    name.pop_back();
  }
  if (name.empty() || name.find('/') != std::string::npos || name == "." || name == "..") {
    msg_ = "bad name";
    return true;
  }
  const TreeNode* n = tree_.row(tree_sel_).node;
  auto slash = n->path.find_last_of('/');
  std::string parent = slash == std::string::npos ? tree_.root() : n->path.substr(0, slash);
  if (parent.empty()) parent = "/";
  if (tree_rename_) {
    std::string dest = parent;
    if (dest.back() != '/') dest += '/';
    dest += name;
    if (dest != n->path && rename(n->path.c_str(), dest.c_str()) != 0) {
      msg_ = "rename failed";
      return true;
    }
    if (buf_.path() == n->path) buf_.set_path(dest);
    tree_.reload_dir(parent);
    int idx = tree_.index_of(dest);
    if (idx >= 0) tree_sel_ = static_cast<size_t>(idx);
    return true;
  }
  std::string dir = n->is_dir ? n->path : parent;
  std::string dest = dir;
  if (dest.back() != '/') dest += '/';
  dest += name;
  if (as_dir) {
    if (mkdir(dest.c_str(), 0755) != 0) {
      msg_ = "mkdir failed";
      return true;
    }
  } else {
    int fd = ::open(dest.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
      msg_ = "create failed";
      return true;
    }
    close(fd);
  }
  tree_.reload_dir(dir);
  int idx = tree_.index_of(dest);
  if (idx >= 0) tree_sel_ = static_cast<size_t>(idx);
  return true;
}

bool Editor::handle_tree_input(int k) {
  if (k == Term::kKeyMouse) return true;
  if (k == Term::kKeyEsc) {
    mode_ = Mode::Tree;
    tree_input_.clear();
    return true;
  }
  if (k == Term::kKeyEnter) return commit_tree_input();
  if (k == Term::kKeyBackspace) {
    if (!tree_input_.empty()) {
      size_t p = utf8_prev(tree_input_, tree_input_.size());
      tree_input_.resize(p);
    }
    return true;
  }
  if (k >= 32 && k < 0x1000) {
    char enc[4];
    size_t n = utf8_encode(static_cast<char32_t>(k), enc);
    tree_input_.append(enc, n);
  }
  return true;
}

void Editor::clear_sel() {
  sel_on_ = false;
  sel_line_ = false;
  mouse_drag_ = false;
}

bool Editor::sel_covers(size_t r, size_t c) const {
  if (!sel_on_) return false;
  size_t ar = sel_row_, ac = sel_col_, br = row_, bc = col_;
  if (ar > br || (ar == br && ac > bc)) {
    std::swap(ar, br);
    std::swap(ac, bc);
  }
  if (sel_line_) return r >= ar && r <= br;
  if (r < ar || r > br) return false;
  if (ar == br) return c >= ac && c < bc;
  if (r == ar) return c >= ac;
  if (r == br) return c < bc;
  return true;
}

bool Editor::mouse_to_pos(int my, int mx, size_t* out_row, size_t* out_col) {
  int y0 = kPadV;
  int inner_h = term_.rows() - 2 * kPadV - kFooter;
  int row_i = my - y0;
  if (row_i < 0 || row_i >= inner_h) return false;
  size_t r = static_cast<size_t>(top_ + row_i);
  if (r >= buf_.nlines()) {
    if (buf_.nlines() == 0) return false;
    r = buf_.nlines() - 1;
  }
  int x0 = text_x0();
  int col_disp = mx - x0 + left_;
  if (col_disp < 0) col_disp = 0;
  *out_row = r;
  *out_col = byte_at_width(buf_.line(r), col_disp);
  return true;
}

bool Editor::handle_buffer_mouse() {
  Term::Mouse m;
  if (!term_.last_mouse(&m)) return true;
  int inner_h = term_.rows() - 2 * kPadV - kFooter;
  if (m.button == 64) {
    if (top_ > 0) --top_;
    if (static_cast<int>(row_) >= top_ + inner_h) row_ = static_cast<size_t>(top_ + inner_h - 1);
    return true;
  }
  if (m.button == 65) {
    int max_top = static_cast<int>(buf_.nlines()) - inner_h;
    if (max_top < 0) max_top = 0;
    if (top_ < max_top) ++top_;
    if (static_cast<int>(row_) < top_) row_ = static_cast<size_t>(top_);
    return true;
  }
  if (m.button != 0) return true;
  size_t r, c;
  if (!mouse_to_pos(m.y, m.x, &r, &c)) {
    if (!m.press) mouse_drag_ = false;
    return true;
  }
  if (m.press && !m.motion) {
    row_ = r;
    col_ = c;
    set_curswant();
    return true;
  }
  return true;
}

bool Editor::handle_normal(int k) {
  if (k == Term::kKeyMouse) return handle_buffer_mouse();
  if (space_pending_) {
    space_pending_ = false;
    if (k == 'e' || k == 'E') {
      msg_.clear();
      open_tree();
      return true;
    }
    if (k == 'p' || k == 'P') {
      msg_.clear();
      open_find(Finder::Mode::Files);
      return true;
    }
    if (k == 'f' || k == 'F') {
      msg_.clear();
      open_find(Finder::Mode::Words);
      return true;
    }
    if (k == 'l' || k == 'L') {
      msg_.clear();
      open_find_buffer();
      return true;
    }
    if (k == 't' || k == 'T') {
      msg_.clear();
      open_shell();
      return true;
    }
    if (k == 'k' || k == 'K') {
      msg_.clear();
      open_agent();
      return true;
    }
    if (k == ' ') {
      space_pending_ = true;
      return true;
    }
    // Space was a leader, not an insert. Drop the follow-up if it is not E.
    if (k == Term::kKeyEsc) return true;
  }
  msg_.clear();
  if (k == ' ') {
    space_pending_ = true;
    return true;
  }
  if (k == 'v') {
    sel_on_ = !sel_on_ || sel_line_;
    sel_line_ = false;
    if (sel_on_) {
      sel_row_ = row_;
      sel_col_ = col_;
    }
    return true;
  }
  if (k == 'V') {
    sel_on_ = !sel_on_ || !sel_line_;
    sel_line_ = true;
    if (sel_on_) {
      sel_row_ = row_;
      sel_col_ = col_;
    }
    return true;
  }
  if (k == Term::kKeyEsc) {
    clear_sel();
    return true;
  }
  if (k == 'i' || k == 'a' || k == 'I' || k == 'A' || k == 'o' || k == 'O') {
    if (buf_.binary()) {
      msg_ = "binary";
      return true;
    }
  }
  if (k == 'i') {
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'a') {
    move_right();
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'o') {
    const std::string& ln = buf_.line(row_);
    buf_.split(row_, ln.size());
    row_ += 1;
    col_ = 0;
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'O') {
    buf_.split(row_, 0);
    col_ = 0;
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'I') {
    col_ = 0;
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'A') {
    col_ = buf_.line(row_).size();
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'h' || k == Term::kKeyLeft) {
    move_left();
    return true;
  }
  if (k == 'l' || k == Term::kKeyRight) {
    move_right();
    return true;
  }
  if (k == 'j' || k == Term::kKeyDown) {
    move_down();
    return true;
  }
  if (k == 'k' || k == Term::kKeyUp) {
    move_up();
    return true;
  }
  if (k == '0' || k == Term::kKeyHome) {
    col_ = 0;
    set_curswant();
    return true;
  }
  if (k == '$' || k == Term::kKeyEnd) {
    col_ = buf_.line(row_).size();
    set_curswant();
    return true;
  }
  if (k == 'x') {
    buf_.erase(row_, col_);
    set_curswant();
    return true;
  }
  if (k == ':') {
    mode_ = Mode::Command;
    cmd_.clear();
    return true;
  }
  if (k == Term::kKeyCtrlD) {
    int jump = std::max(1, (term_.rows() - 2 * kPadV - kFooter) / 2);
    row_ = std::min(buf_.nlines() - 1, row_ + static_cast<size_t>(jump));
    col_ = byte_at_width(buf_.line(row_), curswant_);
    return true;
  }
  if (k == Term::kKeyCtrlU) {
    int jump = std::max(1, (term_.rows() - 2 * kPadV - kFooter) / 2);
    if (row_ < static_cast<size_t>(jump)) row_ = 0;
    else row_ -= static_cast<size_t>(jump);
    col_ = byte_at_width(buf_.line(row_), curswant_);
    return true;
  }
  return true;
}

bool Editor::handle_insert(int k) {
  if (k == Term::kKeyEsc) {
    mode_ = Mode::Normal;
    if (col_ > 0) col_ = utf8_prev(buf_.line(row_), col_);
    set_curswant();
    return true;
  }
  if (k == Term::kKeyEnter) {
    buf_.split(row_, col_);
    row_ += 1;
    col_ = 0;
    set_curswant();
    return true;
  }
  if (k == Term::kKeyBackspace) {
    buf_.backspace(&row_, &col_);
    set_curswant();
    return true;
  }
  if (k == Term::kKeyDel) {
    buf_.erase(row_, col_);
    set_curswant();
    return true;
  }
  if (k == Term::kKeyLeft) {
    move_left();
    return true;
  }
  if (k == Term::kKeyRight) {
    move_right();
    return true;
  }
  if (k == Term::kKeyUp) {
    move_up();
    return true;
  }
  if (k == Term::kKeyDown) {
    move_down();
    return true;
  }
  if (k == Term::kKeyMouse) return handle_buffer_mouse();
  if (k >= 32 && k < 0x1000) {
    buf_.insert(row_, col_, static_cast<char32_t>(k));
    char enc[4];
    col_ += utf8_encode(static_cast<char32_t>(k), enc);
    set_curswant();
    return true;
  }
  return true;
}

bool Editor::handle_command(int k) {
  if (k == Term::kKeyMouse) return true;
  if (k == Term::kKeyEsc) {
    mode_ = Mode::Normal;
    cmd_.clear();
    return true;
  }
  if (k == Term::kKeyEnter) {
    bool ok = do_command(cmd_);
    cmd_.clear();
    if (!want_quit_ && mode_ == Mode::Command) mode_ = Mode::Normal;
    return ok || !want_quit_;
  }
  if (k == Term::kKeyBackspace) {
    if (!cmd_.empty()) {
      size_t p = utf8_prev(cmd_, cmd_.size());
      cmd_.resize(p);
    } else {
      mode_ = Mode::Normal;
    }
    return true;
  }
  if (k >= 32 && k < 0x1000) {
    char enc[4];
    size_t n = utf8_encode(static_cast<char32_t>(k), enc);
    cmd_.append(enc, n);
  }
  return true;
}

bool Editor::do_command(const std::string& cmd) {
  if (!cmd.empty()) {
    bool all_digit = true;
    for (char c : cmd) {
      if (c < '0' || c > '9') {
        all_digit = false;
        break;
      }
    }
    if (all_digit || cmd == "$") {
      size_t n = buf_.nlines();
      if (n == 0) n = 1;
      size_t dest = n;
      if (all_digit) {
        dest = 0;
        for (char c : cmd) dest = dest * 10 + static_cast<size_t>(c - '0');
        if (dest == 0) dest = 1;
        if (dest > n) dest = n;
      }
      row_ = dest - 1;
      col_ = 0;
      set_curswant();
      return true;
    }
  }
  if (cmd == "q") return quit_if_ok();
  if (cmd == "q!") {
    want_quit_ = true;
    return true;
  }
  if (cmd == "w") {
    if (buf_.binary()) {
      msg_ = "binary, not written";
      return true;
    }
    if (buf_.path().empty()) {
      msg_ = "no file name";
      return true;
    }
    if (!buf_.save()) {
      msg_ = "write failed";
      return true;
    }
    msg_ = "written";
    return true;
  }
  if (cmd == "wq" || cmd == "x") {
    if (buf_.binary()) {
      msg_ = "binary, not written";
      return true;
    }
    if (buf_.path().empty()) {
      msg_ = "no file name";
      return true;
    }
    if (!buf_.save()) {
      msg_ = "write failed";
      return true;
    }
    want_quit_ = true;
    return true;
  }
  if (cmd.rfind("e ", 0) == 0) {
    std::string path = cmd.substr(2);
    if (!open(path)) msg_ = "cannot open";
    row_ = col_ = 0;
    top_ = left_ = 0;
    return true;
  }
  if (cmd.rfind("w ", 0) == 0) {
    std::string path = cmd.substr(2);
    if (!buf_.save_as(path)) {
      msg_ = "write failed";
      return true;
    }
    msg_ = "written";
    return true;
  }
  if (begin_subst(cmd)) return true;
  msg_ = "not an editor command";
  return true;
}

namespace {

std::string subst_once(const std::string& line, const std::string& pat, const std::string& rep,
                       bool all, int* n) {
  if (pat.empty()) return line;
  std::string out;
  size_t i = 0;
  int c = 0;
  while (i < line.size()) {
    size_t p = line.find(pat, i);
    if (p == std::string::npos) {
      out.append(line, i, std::string::npos);
      break;
    }
    out.append(line, i, p - i);
    out += rep;
    i = p + pat.size();
    ++c;
    if (!all) {
      out.append(line, i, std::string::npos);
      break;
    }
    if (pat.empty()) break;
  }
  if (n) *n += c;
  return out;
}

bool parse_s(const std::string& cmd, std::string* pat, std::string* rep, bool* global, bool* project) {
  *global = false;
  *project = false;
  std::string s = cmd;
  if (s.rfind("%s", 0) == 0)
    s = s.substr(2);
  else if (s.rfind("s", 0) == 0)
    s = s.substr(1);
  else
    return false;
  if (s.empty() || s[0] != '/') return false;
  size_t a = 1;
  size_t b = s.find('/', a);
  if (b == std::string::npos) return false;
  size_t c = s.find('/', b + 1);
  if (c == std::string::npos) return false;
  *pat = s.substr(a, b - a);
  *rep = s.substr(b + 1, c - (b + 1));
  std::string flags = s.substr(c + 1);
  for (char f : flags) {
    if (f == 'g') *global = true;
    else if (f == 'p') *project = true;
  }
  return !pat->empty();
}

}  // namespace

bool Editor::begin_subst(const std::string& cmd) {
  std::string pat, rep;
  bool glob = false, proj = false;
  if (!parse_s(cmd, &pat, &rep, &glob, &proj)) return false;
  subst_pat_ = pat;
  subst_rep_ = rep;
  subst_global_ = glob;
  subst_project_ = proj;
  subst_hits_.clear();
  subst_top_ = 0;

  auto add_lines = [&](const std::string& path, const std::vector<std::string>& lines) {
    for (size_t i = 0; i < lines.size(); ++i) {
      int n = 0;
      std::string after = subst_once(lines[i], pat, rep, glob, &n);
      if (n == 0) continue;
      SubstHit h;
      h.path = path;
      h.line = static_cast<int>(i + 1);
      h.before = lines[i];
      h.after = after;
      subst_hits_.push_back(h);
      if (subst_hits_.size() >= 200) return;
    }
  };

  if (proj) {
    Finder walk;
    walk.collect("");
    for (const auto& path : walk.files()) {
      if (!buf_.path().empty() && path == buf_.path()) {
        add_lines(path, buf_.lines());
        continue;
      }
      std::ifstream in(path);
      if (!in) continue;
      std::vector<std::string> lines;
      std::string line;
      while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
      }
      add_lines(path, lines);
      if (subst_hits_.size() >= 200) break;
    }
  } else {
    add_lines(buf_.path(), buf_.lines());
  }
  if (subst_hits_.empty()) {
    msg_ = "no match";
    return true;
  }
  mode_ = Mode::Subst;
  return true;
}

void Editor::draw_subst() {
  if (mode_ != Mode::Subst) return;
  Box b = tree_box(term_.rows(), term_.cols());
  if (b.w < 10 || b.h < 6) return;
  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  char title[96];
  std::snprintf(title, sizeof(title), " REPLACE  %s  %zu  Y/N ",
                subst_project_ ? "PROJECT" : "FILE", subst_hits_.size());
  draw_box_frame(term_, b, title, border, bg);
  const int tx = b.x + 2;
  const int tw = b.w - 4;
  const int inner_h = b.h - 2;
  constexpr int kCard = 3;
  int cards = inner_h / kCard;
  if (cards < 1) cards = 1;
  int max_top = static_cast<int>(subst_hits_.size()) - cards;
  if (max_top < 0) max_top = 0;
  if (subst_top_ < 0) subst_top_ = 0;
  if (subst_top_ > max_top) subst_top_ = max_top;
  for (int i = 0; i < cards; ++i) {
    size_t idx = static_cast<size_t>(subst_top_ + i);
    int y = b.y + 1 + i * kCard;
    if (idx >= subst_hits_.size() || y + 1 >= b.y + b.h - 1) break;
    const SubstHit& h = subst_hits_[idx];
    std::string name = h.path;
    auto sl = name.find_last_of('/');
    if (sl != std::string::npos) name = name.substr(sl + 1);
    if (name.empty()) name = "[buffer]";
    std::string loc = name + ":" + std::to_string(h.line);
    clip_put(term_, y, tx, tw, loc, kTheme.gray_dim, bg, false);
    clip_put(term_, y + 1, tx, tw, "- " + h.before, kTheme.error, bg, false);
    if (y + 2 < b.y + b.h - 1)
      clip_put(term_, y + 2, tx, tw, "+ " + h.after, kTheme.success, bg, false);
  }
}

bool Editor::apply_subst() {
  int n = 0;
  if (!subst_project_) {
    for (const auto& h : subst_hits_) {
      size_t i = static_cast<size_t>(h.line - 1);
      if (i >= buf_.nlines()) continue;
      if (buf_.line(i) != h.before) continue;
      buf_.set_line(i, h.after);
      ++n;
    }
  } else {
    std::string cur = buf_.path();
    std::string last;
    std::vector<std::string> lines;
    auto flush = [&]() {
      if (last.empty() || last == cur) return;
      std::ofstream out(last, std::ios::binary);
      if (!out) return;
      for (size_t i = 0; i < lines.size(); ++i) {
        out << lines[i];
        if (i + 1 < lines.size()) out << '\n';
      }
    };
    for (const auto& h : subst_hits_) {
      if (h.path == cur) {
        size_t i = static_cast<size_t>(h.line - 1);
        if (i < buf_.nlines() && buf_.line(i) == h.before) {
          buf_.set_line(i, h.after);
          ++n;
        }
        continue;
      }
      if (h.path != last) {
        flush();
        last = h.path;
        lines.clear();
        std::ifstream in(last);
        std::string line;
        while (in && std::getline(in, line)) {
          if (!line.empty() && line.back() == '\r') line.pop_back();
          lines.push_back(std::move(line));
        }
      }
      size_t i = static_cast<size_t>(h.line - 1);
      if (i < lines.size() && lines[i] == h.before) {
        lines[i] = h.after;
        ++n;
      }
    }
    flush();
  }
  subst_hits_.clear();
  mode_ = Mode::Normal;
  msg_ = std::to_string(n) + " substitutions";
  return true;
}

bool Editor::handle_subst(int k) {
  if (k == Term::kKeyMouse) return true;
  if (k == 'y' || k == 'Y') return apply_subst();
  if (k == 'n' || k == 'N' || k == Term::kKeyEsc) {
    subst_hits_.clear();
    mode_ = Mode::Normal;
    msg_ = "replace aborted";
    return true;
  }
  if (k == 'j' || k == Term::kKeyDown) {
    ++subst_top_;
    return true;
  }
  if (k == 'k' || k == Term::kKeyUp) {
    if (subst_top_ > 0) --subst_top_;
    return true;
  }
  return true;
}

bool Editor::quit_if_ok() {
  if (buf_.dirty()) {
    msg_ = "no write since last change (:q! to quit)";
    return true;
  }
  want_quit_ = true;
  return true;
}

void Editor::set_curswant() { curswant_ = display_width(buf_.line(row_), col_); }

void Editor::move_left() {
  if (col_ > 0) col_ = utf8_prev(buf_.line(row_), col_);
  set_curswant();
}

void Editor::move_right() {
  const std::string& ln = buf_.line(row_);
  if (col_ < ln.size()) col_ = utf8_next(ln, col_);
  set_curswant();
}

void Editor::move_up() {
  if (row_ > 0) {
    row_ -= 1;
    col_ = byte_at_width(buf_.line(row_), curswant_);
  }
}

void Editor::move_down() {
  if (row_ + 1 < buf_.nlines()) {
    row_ += 1;
    col_ = byte_at_width(buf_.line(row_), curswant_);
  }
}

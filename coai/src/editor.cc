#include "editor.h"

#include "debug.h"
#include "filetype.h"
#include "syntax.h"
#include "utf8.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <sstream>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace {
constexpr int kPadV = 1;
constexpr int kPadH = 2;
constexpr int kFooter = 2;  // status + accent bar
const char kCmdPrefix[] = " > ";

struct HelpItem {
  const char* icon;
  const char* key;
  const char* desc;
};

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

constexpr int kTermPad = 1;

void shell_inner(int rows, int cols, Box* b, int* tx, int* ty, int* iw, int* ih) {
  *b = tree_box(rows, cols);
  *iw = std::max(1, b->w - 2 * kTermPad);
  *ih = std::max(1, b->h - 2);  // top + bottom rails
  *tx = b->x + kTermPad;
  *ty = b->y + 1;
}

void shell_sel_norm(int* y0, int* x0, int* y1, int* x1) {
  if (*y0 > *y1 || (*y0 == *y1 && *x0 > *x1)) {
    std::swap(*y0, *y1);
    std::swap(*x0, *x1);
  }
}

bool shell_sel_hit(int y, int x, int y0, int x0, int y1, int x1) {
  if (y0 < 0) return false;
  shell_sel_norm(&y0, &x0, &y1, &x1);
  if (y < y0 || y > y1) return false;
  if (y0 == y1) return x >= x0 && x <= x1;
  if (y == y0) return x >= x0;
  if (y == y1) return x <= x1;
  return true;
}

Rgb match_bg() { return {72, 48, 88}; }
Rgb match_cur_bg() { return kTheme.accent; }

void clip_put(Term& term, int y, int x, int max_w, const std::string& s, Rgb fg, Rgb bg,
              bool reverse, bool bold = false) {
  if (max_w <= 0) return;
  int dw = display_width(s, s.size());
  std::string slice = s;
  if (dw > max_w) {
    slice.resize(byte_at_width(s, max_w));
  }
  term.put_str(y, x, slice, fg, bg, reverse, bold);
}

void put_match_span(Term& term, int y, int x, int max_w, const std::string& s, size_t col, size_t len,
                    Rgb fg, Rgb bg) {
  clip_put(term, y, x, max_w, s, fg, bg, false);
  if (max_w < 1 || len == 0 || col >= s.size()) return;
  size_t end = col + len;
  if (end > s.size()) end = s.size();
  int x0 = display_width(s, col);
  int x1 = display_width(s, end);
  if (x0 >= max_w) return;
  int hw = x1 - x0;
  if (x0 + hw > max_w) hw = max_w - x0;
  if (hw < 1) return;
  clip_put(term, y, x + x0, hw, s.substr(col, end - col), kTheme.text_primary, match_bg(), false);
}

void put_byte_hl(Term& term, int y, int x, int max_w, const std::string& s, size_t a, size_t b, Rgb fg,
                 Rgb bg) {
  if (max_w < 1 || a >= b || a >= s.size()) return;
  if (b > s.size()) b = s.size();
  int x0 = display_width(s, a);
  int x1 = display_width(s, b);
  if (x0 >= max_w) return;
  int hw = x1 - x0;
  if (x0 + hw > max_w) hw = max_w - x0;
  if (hw < 1) return;
  clip_put(term, y, x + x0, hw, s.substr(a, b - a), fg, bg, false);
}

Rgb mix_rgb(Rgb a, Rgb b, int aw, int bw) {
  auto m = [&](uint8_t x, uint8_t y) {
    return static_cast<uint8_t>((x * aw + y * bw) / (aw + bw));
  };
  return {m(a.r, b.r), m(a.g, b.g), m(a.b, b.b)};
}

size_t wrap_end(const std::string& s, size_t start, int width) {
  if (width < 1) width = 1;
  size_t i = start;
  size_t last_brk = start;
  int w = 0;
  while (i < s.size()) {
    if (s[i] == '\n') break;
    char32_t cp;
    size_t n = utf8_decode(s.data() + i, s.size() - i, &cp);
    if (!n) break;
    int rw = rune_width(cp);
    if (rw <= 0) {
      i += n;
      continue;
    }
    if (w + rw > width && i > start) break;
    w += rw;
    i += n;
    if (cp == U' ' || cp == U'\t' || is_cjk(cp) || is_cjk_punct(cp)) last_brk = i;
  }
  if (last_brk > start && i < s.size() && s[i] != '\n' && last_brk < i) i = last_brk;
  if (i == start && i < s.size() && s[i] != '\n') {
    char32_t cp;
    size_t n = utf8_decode(s.data() + i, s.size() - i, &cp);
    if (n) i += n;
  }
  return i;
}

std::vector<std::string> wrap_plain(const std::string& s, int width) {
  std::vector<std::string> out;
  if (width < 1) width = 1;
  if (s.empty()) {
    out.emplace_back();
    return out;
  }
  size_t i = 0;
  while (i < s.size()) {
    if (s[i] == '\n') {
      out.emplace_back();
      ++i;
      continue;
    }
    size_t e = wrap_end(s, i, width);
    if (e == i) break;
    std::string cur = s.substr(i, e - i);
    while (!cur.empty() && cur.back() == ' ') cur.pop_back();
    out.push_back(std::move(cur));
    i = e;
    while (i < s.size() && s[i] == ' ') ++i;
    if (i < s.size() && s[i] == '\n') ++i;
  }
  if (out.empty()) out.emplace_back();
  return out;
}

struct MdSeg {
  std::string s;
  std::vector<Syn> tok;
};

void wrap_md(const std::string& line, const std::vector<Syn>& tok, int width, std::vector<MdSeg>* out) {
  if (width < 1) width = 1;
  auto syn_at = [&](size_t i) { return i < tok.size() ? tok[i] : Syn::Text; };
  if (line.empty()) {
    out->push_back({});
    return;
  }
  size_t i = 0;
  while (i < line.size()) {
    size_t e = wrap_end(line, i, width);
    if (e == i) break;
    MdSeg seg;
    seg.s = line.substr(i, e - i);
    for (size_t k = i; k < e; ++k) seg.tok.push_back(syn_at(k));
    while (!seg.s.empty() && seg.s.back() == ' ') {
      seg.s.pop_back();
      if (!seg.tok.empty()) seg.tok.pop_back();
    }
    out->push_back(std::move(seg));
    i = e;
    while (i < line.size() && line[i] == ' ') ++i;
  }
  if (out->empty()) out->push_back({});
}

void clip_put_syn(Term& term, int y, int x, int max_w, const std::string& s, const std::vector<Syn>& tok,
                  Rgb fg0, Rgb bg) {
  if (max_w <= 0) return;
  int col = 0;
  size_t i = 0;
  while (i < s.size() && col < max_w) {
    char32_t cp;
    size_t n = utf8_decode(s.data() + i, s.size() - i, &cp);
    if (!n) break;
    int rw = rune_width(cp);
    if (rw <= 0) {
      i += n;
      continue;
    }
    if (col + rw > max_w) break;
    Rgb fg = i < tok.size() ? syn_color(tok[i]) : fg0;
    if (i < tok.size() && (tok[i] == Syn::Heading || tok[i] == Syn::Keyword)) fg = syn_color(Syn::Code);
    bool bold = i < tok.size() && syn_bold(tok[i]);
    char enc[4];
    size_t en = utf8_encode(cp, enc);
    clip_put(term, y, x + col, rw, std::string(enc, en), fg, bg, false, bold);
    col += rw;
    i += n;
  }
}

const char kReplyIcon[] = "";
const char kToolBullet[] = "◆ ";

struct AgentVis {
  std::string s;
  std::string detail;
  std::vector<Syn> tok;
  bool user = false;
  bool chip = false;
  bool lead = false;
  bool tool = false;
  bool ok = true;
};

int agent_icon_w() {
  int iw = display_width(kReplyIcon, std::strlen(kReplyIcon));
  return iw < 1 ? 1 : iw;
}

void agent_layout(int reply_w, int* text_w, int* tool_w) {
  int inner = reply_w - 2;
  int tw = inner - 2 - agent_icon_w();
  int kw = inner - 2;
  if (tw < 1) tw = 1;
  if (kw < 1) kw = 1;
  if (text_w) *text_w = tw;
  if (tool_w) *tool_w = kw;
}

std::string tool_base(const std::string& path) {
  size_t sl = path.rfind('/');
  return (sl != std::string::npos && sl + 1 < path.size()) ? path.substr(sl + 1) : path;
}

std::string tool_clip(std::string s, size_t max) {
  for (char& c : s)
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  while (!s.empty() && s.back() == ' ') s.pop_back();
  if (s.size() > max) {
    s.resize(max);
    s += "...";
  }
  return s;
}

int tool_nlines(const std::string& s) {
  if (s.empty() || s == "(empty)" || s.compare(0, 6, "error:") == 0) return 0;
  int n = 0;
  for (char c : s)
    if (c == '\n') ++n;
  if (s.back() != '\n') ++n;
  return n;
}

std::string tool_verb(const std::string& name) {
  if (name == "read") return "Read";
  if (name == "write") return "Wrote";
  if (name == "str_replace") return "Edited";
  if (name == "list") return "Listed";
  if (name == "grep") return "Searched";
  if (name == "shell") return "Ran";
  if (name == "mkdir") return "Created";
  if (name == "todo") return "Todo";
  if (name == "wait") return "Waited";
  if (name == "buffer") return "Buffer";
  if (name.empty()) return "Tool";
  std::string s = name;
  if (s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 'a' + 'A');
  return s;
}

bool tool_foldable(const std::string& name) {
  return name == "read" || name == "list" || name == "grep";
}

std::string tool_target(const AgentTurn& t) {
  if (t.tool == "grep") {
    std::string p = t.path;
    if (p.size() >= 2 && p.front() == '"' && p.back() == '"') p = p.substr(1, p.size() - 2);
    return '"' + tool_clip(p, 28) + '"';
  }
  if (t.tool == "shell" || t.tool == "wait") return tool_clip(t.path, 36);
  return tool_base(t.path);
}

std::string tool_detail(const AgentTurn& t) {
  if (!t.ok) {
    std::string e = t.text;
    if (e.compare(0, 7, "error: ") == 0) e = e.substr(7);
    e = tool_clip(e, 28);
    return e.empty() ? std::string() : "  " + e;
  }
  int n = tool_nlines(t.text);
  if (t.tool == "read") {
    if (t.text == "(empty)") return "  (empty)";
    if (n > 0) return n == 1 ? "  (1 line)" : "  (" + std::to_string(n) + " lines)";
  } else if (t.tool == "grep") {
    if (t.text.find("no matches") != std::string::npos) return "  (no matches)";
    if (n > 0) return n == 1 ? "  (1 match)" : "  (" + std::to_string(n) + " matches)";
  } else if (t.tool == "list") {
    if (n > 0) return n == 1 ? "  (1 item)" : "  (" + std::to_string(n) + " items)";
  } else if (t.tool == "write") {
    size_t lp = t.text.rfind('(');
    if (lp != std::string::npos && t.text.back() == ')')
      return "  " + t.text.substr(lp);
  }
  return {};
}

void tool_row(const AgentTurn* a, size_t n, AgentVis* v) {
  v->tool = true;
  v->ok = true;
  for (size_t k = 0; k < n; ++k)
    if (!a[k].ok) v->ok = false;
  v->s = kToolBullet;
  if (n == 1) {
    v->s += tool_verb(a[0].tool);
    std::string tgt = tool_target(a[0]);
    if (!tgt.empty()) {
      v->s += ' ';
      v->s += tgt;
    }
    v->detail = tool_detail(a[0]);
    return;
  }
  int nread = 0, nlist = 0, ngrep = 0;
  std::vector<std::string> reads;
  for (size_t k = 0; k < n; ++k) {
    if (a[k].tool == "read") {
      ++nread;
      if (!a[k].path.empty()) reads.push_back(tool_base(a[k].path));
    } else if (a[k].tool == "list")
      ++nlist;
    else
      ++ngrep;
  }
  bool first = true;
  auto add = [&](const std::string& x) {
    if (!first) v->s += ", ";
    first = false;
    v->s += x;
  };
  if (nread) {
    if (!nlist && !ngrep && !reads.empty() && nread <= 3) {
      std::string s = "Read ";
      for (size_t k = 0; k < reads.size(); ++k) {
        if (k) s += ", ";
        s += reads[k];
      }
      add(s);
    } else {
      add(nread == 1 ? "Read 1 file" : "Read " + std::to_string(nread) + " files");
    }
  }
  if (ngrep) add(ngrep == 1 ? "Searched" : "Searched " + std::to_string(ngrep));
  if (nlist) add(nlist == 1 ? "Listed" : "Listed " + std::to_string(nlist));
}

std::vector<AgentVis> vis_agent(const std::vector<AgentTurn>& turns, int text_w, int tool_w) {
  std::vector<AgentVis> lines;
  int md_state = 0;
  for (size_t ti = 0; ti < turns.size();) {
    const AgentTurn& t = turns[ti];
    if (t.kind == AgentTurn::User) {
      auto wrapped = wrap_plain(t.text, text_w);
      for (size_t i = 0; i < wrapped.size(); ++i) {
        AgentVis v;
        v.s = wrapped[i];
        v.user = true;
        v.chip = (i == 0);
        lines.push_back(std::move(v));
      }
      lines.push_back({});
      ++ti;
      continue;
    }
    if (t.kind == AgentTurn::Tool) {
      size_t tj = ti + 1;
      if (tool_foldable(t.tool)) {
        while (tj < turns.size() && turns[tj].kind == AgentTurn::Tool && tool_foldable(turns[tj].tool))
          ++tj;
      }
      AgentVis row;
      tool_row(&turns[ti], tj - ti, &row);
      std::string full = row.s + row.detail;
      auto wrapped = wrap_plain(full, tool_w);
      for (size_t i = 0; i < wrapped.size(); ++i) {
        AgentVis v;
        v.s = wrapped[i];
        v.tool = true;
        v.ok = row.ok;
        lines.push_back(std::move(v));
      }
      ti = tj;
      continue;
    }
    std::string text = t.text;
    size_t tp = text.find("<tool");
    if (tp != std::string::npos) text.resize(tp);
    if (!text.empty()) {
      size_t p = 0;
      bool lead = true;
      for (;;) {
        size_t nl = text.find('\n', p);
        std::string line = text.substr(p, nl == std::string::npos ? nl : nl - p);
        if (line.empty() && nl == std::string::npos && p == text.size() && p > 0) break;
        std::vector<Syn> tok;
        md_state = highlight_line("markdown", line, md_state, &tok);
        std::vector<MdSeg> segs;
        wrap_md(line, tok, text_w, &segs);
        for (auto& seg : segs) {
          AgentVis v;
          v.s = std::move(seg.s);
          v.tok = std::move(seg.tok);
          if (lead && !v.s.empty()) {
            v.lead = true;
            lead = false;
          }
          lines.push_back(std::move(v));
        }
        if (nl == std::string::npos) break;
        p = nl + 1;
      }
      lines.push_back({});
    }
    ++ti;
  }
  return lines;
}

void draw_hline(Term& term, int y, int x, int n, char32_t ch, Rgb fg, Rgb bg) {
  for (int i = 0; i < n; ++i) term.put(y, x + i, ch, fg, bg);
}

void draw_shell_rail(Term& term, int y, int x, int w, Rgb border, Rgb bg, bool top) {
  if (w < 2) return;
  term.fill_row(y, x, w, bg);
  term.put(y, x, top ? U'╭' : U'╰', border, bg);
  draw_hline(term, y, x + 1, w - 2, U'─', border, bg);
  term.put(y, x + w - 1, top ? U'╮' : U'╯', border, bg);
}

Box find_query_box(int rows, int cols) { return command_box(rows, cols); }

void find_pair_boxes(int rows, int cols, Box* list, Box* content, bool wide_list = false) {
  Box q = find_query_box(rows, cols);
  Box band;
  band.x = q.x;
  band.w = q.w;
  band.y = kPadV;
  band.h = q.y - 1 - band.y;
  if (band.h < 5) band.h = 5;

  constexpr int kGap = 1;
  int list_w = band.w / 3;
  if (wide_list) {
    list_w = (band.w - kGap) * 2 / 3;
    if (list_w > band.w - kGap - 16) list_w = band.w - kGap - 16;
  } else {
    if (list_w < 18) list_w = std::min(18, (band.w - kGap) / 2);
    if (list_w > band.w - kGap - 12) list_w = (band.w - kGap) / 2;
  }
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

void diff_boxes(int rows, int cols, Box* list, Box* commits, Box* left, Box* right) {
  Box band;
  band.x = kPadH;
  band.w = cols - 2 * kPadH;
  if (band.w < 8) band.w = std::max(0, cols);
  band.y = kPadV;
  band.h = rows - 2 * kPadV - kFooter;
  if (band.h < 6) band.h = std::max(0, rows - kFooter);

  constexpr int kGap = 1;
  int list_w = band.w / 5;
  if (list_w < 18) list_w = std::min(18, band.w / 4);
  if (list_w > 28) list_w = 28;
  if (list_w > band.w / 3) list_w = band.w / 3;
  if (list_w < 4) list_w = std::max(0, band.w / 4);

  int commit_h = band.h / 4;
  if (commit_h < 5) commit_h = std::min(5, band.h / 3);
  if (commit_h > 10) commit_h = 10;
  int top_h = band.h - kGap - commit_h;
  if (top_h < 6) {
    top_h = std::max(4, band.h * 2 / 3);
    commit_h = band.h - kGap - top_h;
    if (commit_h < 3) commit_h = 0;
  }

  list->y = band.y;
  list->x = band.x;
  list->h = top_h;
  list->w = list_w;

  int rest = band.x + band.w - (list->x + list->w + kGap);
  int pane = (rest - kGap) / 2;
  if (pane < 8) pane = std::max(0, (rest - kGap) / 2);
  left->y = band.y;
  left->x = list->x + list->w + kGap;
  left->h = top_h;
  left->w = pane;
  right->y = band.y;
  right->x = left->x + left->w + kGap;
  right->h = top_h;
  right->w = band.x + band.w - right->x;
  if (right->w < 0) right->w = 0;

  commits->y = band.y + top_h + kGap;
  commits->x = band.x;
  commits->h = commit_h;
  commits->w = band.w;
  if (commits->y + commits->h > band.y + band.h) commits->h = band.y + band.h - commits->y;
  if (commits->h < 0) commits->h = 0;
}

void agent_boxes(int rows, int cols, Box* reply, Box* prompt) {
  int w = cols / 2;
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

Rgb sel_chip() { return kTheme.bg_raised; }

void draw_sel_chip(Term& term, int y, int x, int max_w, const std::string& s, Rgb fg, Rgb bg) {
  int chip_w = display_width(s, s.size()) + 2;
  if (chip_w > max_w) chip_w = max_w;
  if (chip_w < 1) chip_w = max_w;
  term.fill_row(y, x, chip_w, sel_chip());
  clip_put(term, y, x, max_w, s, fg, sel_chip(), false);
  (void)bg;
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

void draw_agent_wait(Term& term, int y, int x, Rgb bg) {
  timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  int ms = static_cast<int>(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
  constexpr int kBar = 6;
  static const char32_t kShade[] = {U'░', U'▒', U'▓', U'█', U'▓', U'▒'};
  int n = static_cast<int>(sizeof(kShade) / sizeof(kShade[0]));
  int phase = (ms / 140) % n;
  for (int i = 0; i < kBar; ++i) {
    term.put(y, x + i, kShade[(phase + i) % n], kTheme.accent, bg);
  }
}

void draw_run_bar(Term& term, int y) {
  const int cols = term.cols();
  if (y < 0 || y >= term.rows()) return;
  term.fill_row(y, 0, cols, kTheme.bg_dark);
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
    term.put(y, x, U'─', c, kTheme.bg_dark);
  }
}

const HelpItem kHelp[] = {
    {"", "hjkl", "move"},
    {"󰁨", "gg G", "top / bottom"},
    {"", "i a o", "insert"},
    {"󰕌", "u C-r", "undo / redo"},
    {"󰑖", ".", "repeat last change"},
    {"󰆴", "x dw dd", "delete"},
    {"󰉘", ">> <<", "indent / outdent"},
    {"󰆏", "y c p", "yank / change"},
    {"󰬴", "~", "toggle case"},
    {"󰍉", "/ n N *", "search / word"},
    {"󰆍", "C-c C-v", "clipboard"},
    {"󰏪", "Tab", "complete"},
    {"󰆉", "gc", "comment line / sel"},
    {"󰈞", ":w :q", "write / quit"},
    {"󰈔", ":n", "new file"},
    {"", ":google", "2-space indent (override)"},
    {"", ":linux", "8-col tabs (override)"},
    {"", "␣ e", "file tree"},
    {"󰈞", "␣ p", "find files"},
    {"󰍉", "␣ f", "words in files"},
    {"󰍉", "␣ l", "words in buffer"},
    {"󰓻", "␣ g", "go to def"},
    {"󰁮", "␣ b", "tag back"},
    {"󰈙", "␣ o", "outline"},
    {"", "␣ j", "git diff"},
    {"󰯌", "␣ v", "vsplit"},
    {"󰯌", "␣ w", "other pane"},
    {"", "␣ t", "terminal"},
    {"󰚩", "␣ k", "agent"},
    {"󰋖", "␣ h", "this help"},
    {"󰈔", ":ls", "buffers"},
    {"󰌑", "Enter", "tree: open"},
    {"󰓩", "t", "tree: tab"},
    {"󰯌", "s", "tree: split"},
    {"󰗮", "h", "tree: hex"},
    {"󰁮", "x", "tree: fold"},
    {"󰐕", "a", "tree: add"},
    {"󰏫", "m", "tree: rename"},
    {"󰆴", "d", "tree: delete [y/n]"},
    {"󰆏", "yr", "tree: yank rel"},
    {"󰆏", "ya", "tree: yank abs"},
    {nullptr, nullptr, nullptr},
};

char32_t flip_ascii_case(char32_t cp) {
  if (cp >= 'a' && cp <= 'z') return cp - ('a' - 'A');
  if (cp >= 'A' && cp <= 'Z') return cp + ('a' - 'A');
  return cp;
}

bool rm_tree(const std::string& path) {
  struct stat st {};
  if (lstat(path.c_str(), &st) != 0) return false;
  if (!S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) return unlink(path.c_str()) == 0;
  DIR* d = opendir(path.c_str());
  if (!d) return false;
  while (dirent* e = readdir(d)) {
    if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) continue;
    std::string kid = path;
    if (kid.back() != '/') kid += '/';
    kid += e->d_name;
    if (!rm_tree(kid)) {
      closedir(d);
      return false;
    }
  }
  closedir(d);
  return rmdir(path.c_str()) == 0;
}
}  // namespace

Editor::Editor(Term& term, bool splash) : term_(term), splash_(splash) {
  clock_gettime(CLOCK_MONOTONIC, &pomo_t0_);
}

bool Editor::show_tabs() const {
  if (splash_) return false;
  if (!bufs_.empty()) return true;
  return !buf_.path().empty() || buf_.dirty();
}

int Editor::text_top() const { return show_tabs() ? 2 : kPadV; }

int Editor::text_inner_h() const {
  int h = term_.rows() - text_top() - kPadV - kFooter;
  return h < 1 ? 1 : h;
}

std::string tab_name(const Buffer& b) {
  std::string p = b.path();
  auto sl = p.find_last_of('/');
  if (sl != std::string::npos) p = p.substr(sl + 1);
  if (p.empty()) p = "[no name]";
  if (b.dirty()) p += " ";
  return p;
}

void Editor::pomo_label(char* out, size_t n, Rgb* fg, int* fill) const {
  timespec now {};
  clock_gettime(CLOCK_MONOTONIC, &now);
  long elapsed = (now.tv_sec - pomo_t0_.tv_sec);
  if (elapsed < 0) elapsed = 0;
  constexpr long kWork = 45 * 60;
  constexpr long kIdle = 5 * 60;
  long cycle = kWork + kIdle;
  long t = elapsed % cycle;
  bool work = t < kWork;
  long used = work ? t : (t - kWork);
  long span = work ? kWork : kIdle;
  long left = work ? (kWork - t) : (cycle - t);
  int mm = static_cast<int>(left / 60);
  int ss = static_cast<int>(left % 60);
  if (fg) *fg = work ? kTheme.accent : kTheme.text_secondary;
  if (fill) {
    int nfill = span > 0 ? static_cast<int>((used * 8 + span / 2) / span) : 0;
    if (nfill < 0) nfill = 0;
    if (nfill > 8) nfill = 8;
    *fill = nfill;
  }
  std::snprintf(out, n, work ? "🍅 %d:%02d" : "󰒲 %d:%02d", mm, ss);
}

int Editor::pomo_width() const {
  char buf[32];
  Rgb fg;
  pomo_label(buf, sizeof(buf), &fg, nullptr);
  return display_width(buf, std::strlen(buf)) + 1 + 8;
}

void Editor::draw_pomo() {
  if (splash_) return;
  char buf[32];
  Rgb fg;
  int fill = 0;
  pomo_label(buf, sizeof(buf), &fg, &fill);
  int w = display_width(buf, std::strlen(buf));
  int x = term_.cols() - kPadH - w - 1 - 8;
  if (x < 0) x = 0;
  term_.put_str(0, x, buf, fg, kTheme.bg_dark);
  int tx = x + w + 1;
  for (int i = 0; i < 8; ++i) {
    Rgb c = i < fill ? fg : kTheme.gray_dim;
    term_.put(0, tx + i, i < fill ? U'━' : U'─', c, kTheme.bg_dark);
  }
}

void Editor::draw_tabs() {
  tab_hits_.clear();
  if (!show_tabs()) return;
  const int cols = term_.cols();
  term_.fill_row(0, 0, cols, kTheme.bg_dark);
  int x = 1;
  int tab_max = cols - kPadH - pomo_width();
  if (tab_max < 8) tab_max = cols / 2;
  auto draw_one = [&](const std::string& name, const std::string& path, bool on, bool dirty,
                      size_t idx) {
    std::string label = std::string(" ") + file_icon(path, false, false) + " " + name + " ";
    int w = display_width(label, label.size());
    if (x >= tab_max) return;
    if (x + w > tab_max) w = tab_max - x;
    Rgb bg = on ? kTheme.bg_light : kTheme.bg_dark;
    Rgb fg = dirty ? kTheme.accent : (on ? kTheme.text_primary : kTheme.gray_dim);
    term_.fill_row(0, x, w, bg);
    clip_put(term_, 0, x, w, label, fg, bg, false);
    TabHit t;
    t.x0 = x;
    t.x1 = x + w;
    t.idx = idx;
    tab_hits_.push_back(t);
    x += w;
  };
  draw_one(tab_name(buf_), buf_.path(), true, buf_.dirty(), static_cast<size_t>(-1));
  for (size_t i = 0; i < bufs_.size(); ++i) {
    if (!buf_.path().empty() && bufs_[i].buf.path() == buf_.path()) continue;
    draw_one(tab_name(bufs_[i].buf), bufs_[i].buf.path(), false, bufs_[i].buf.dirty(), i);
  }
  draw_run_bar(term_, 1);
}

bool Editor::click_tab(int mx) {
  for (const auto& t : tab_hits_) {
    if (mx >= t.x0 && mx < t.x1) {
      if (t.idx != static_cast<size_t>(-1)) switch_buf(t.idx);
      return true;
    }
  }
  return false;
}

bool Editor::scratch_empty() const {
  if (!buf_.path().empty() || buf_.dirty()) return false;
  if (buf_.nlines() > 1) return false;
  return buf_.nlines() == 0 || buf_.line(0).empty();
}

bool Editor::idle() const { return scratch_empty() && bufs_.empty() && !want_scratch_; }

void Editor::sync_splash() { splash_ = idle(); }

void Editor::stash_buf() {
  if (scratch_empty()) return;
  for (auto& s : bufs_) {
    if (!buf_.path().empty() && s.buf.path() == buf_.path()) {
      s.buf = buf_;
      s.row = row_;
      s.col = col_;
      s.top = top_;
      s.curswant = curswant_;
      return;
    }
  }
  SavedBuf s;
  s.buf = buf_;
  s.row = row_;
  s.col = col_;
  s.top = top_;
  s.curswant = curswant_;
  bufs_.push_back(std::move(s));
}

bool Editor::switch_buf(size_t i) {
  if (i >= bufs_.size()) return false;
  stash_buf();
  SavedBuf s = bufs_[i];
  buf_ = s.buf;
  row_ = s.row;
  col_ = s.col;
  top_ = s.top;
  curswant_ = s.curswant;
  wrap_w_ = -1;
  return true;
}

void Editor::swap_with_other() {
  std::swap(buf_, other_.buf);
  std::swap(row_, other_.row);
  std::swap(col_, other_.col);
  std::swap(top_, other_.top);
  std::swap(curswant_, other_.curswant);
  wrap_w_ = -1;
  git_rev_ = static_cast<uint64_t>(-1);
}

void Editor::toggle_split() {
  if (split_) {
    split_ = false;
    other_live_ = false;
    pane_ = 0;
    wrap_w_ = -1;
    return;
  }
  other_.buf = buf_;
  other_.row = row_;
  other_.col = col_;
  other_.top = top_;
  other_.curswant = curswant_;
  other_live_ = true;
  split_ = true;
  pane_ = 0;
  wrap_w_ = -1;
}

bool Editor::close_buf(bool force) {
  if (!force && buf_.dirty()) {
    begin_save_ask(AfterSave::Close);
    return true;
  }
  std::string path = buf_.path();
  for (size_t i = 0; i < bufs_.size(); ++i) {
    if (!path.empty() && bufs_[i].buf.path() == path) {
      bufs_.erase(bufs_.begin() + static_cast<std::ptrdiff_t>(i));
      break;
    }
  }
  if (!bufs_.empty()) {
    SavedBuf s = std::move(bufs_.back());
    bufs_.pop_back();
    buf_ = std::move(s.buf);
    row_ = s.row;
    col_ = s.col;
    top_ = s.top;
    curswant_ = s.curswant;
  } else {
    buf_.new_file("");
    row_ = col_ = 0;
    top_ = 0;
    curswant_ = 0;
    want_scratch_ = false;
  }
  wrap_w_ = -1;
  git_rev_ = static_cast<uint64_t>(-1);
  undo_.clear();
  redo_.clear();
  sync_splash();
  return true;
}

void Editor::open_outline() {
  if (tags_.empty() && !tags_.load()) {
    msg_ = tags_.error().empty() ? "no tags file" : tags_.error();
    return;
  }
  auto hits = tags_.in_file(buf_.path());
  if (hits.empty()) {
    msg_ = "no symbols";
    return;
  }
  std::vector<FindHit> fh;
  for (const auto& t : hits) {
    FindHit h;
    h.kind = FindHit::Word;
    h.path = t.path.empty() ? buf_.path() : t.path;
    int line = t.line;
    if (line <= 0) line = line_of_pattern(h.path, t.pattern);
    h.line = line;
    h.label = t.name;
    if (line > 0) h.label += ":" + std::to_string(line);
    h.col = 0;
    h.len = static_cast<int>(t.name.size());
    fh.push_back(std::move(h));
  }
  finder_.open_hits(Finder::Mode::Outline, std::move(fh));
  find_sel_ = 0;
  find_top_ = 0;
  mode_ = Mode::Find;
}

int Editor::repeat() const { return count_ > 0 ? count_ : 1; }

void Editor::word_begin(size_t* r, size_t* c) const {
  if (buf_.nlines() == 0) {
    *r = *c = 0;
    return;
  }
  size_t row = *r, col = *c;
  const std::string& ln = buf_.line(row);
  if (col > ln.size()) col = ln.size();
  if (col > 0 && col == ln.size()) col = utf8_prev(ln, col);
  char32_t cp = 0;
  if (col < ln.size()) utf8_decode(ln.data() + col, ln.size() - col, &cp);
  if (is_cjk(cp) || is_cjk_punct(cp)) {
    *r = row;
    *c = col;
    return;
  }
  auto is_id = [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == '$'; };
  if (col < ln.size() && is_id(static_cast<unsigned char>(ln[col]))) {
    while (col > 0 && is_id(static_cast<unsigned char>(ln[col - 1]))) --col;
  }
  *r = row;
  *c = col;
}

void Editor::word_end(size_t* r, size_t* c, bool inner) const {
  if (buf_.nlines() == 0) {
    *r = *c = 0;
    return;
  }
  size_t row = *r, col = *c;
  const std::string& ln = buf_.line(row);
  if (col > ln.size()) col = ln.size();
  char32_t cp = 0;
  if (col < ln.size()) utf8_decode(ln.data() + col, ln.size() - col, &cp);
  if (is_cjk(cp) || is_cjk_punct(cp)) {
    col = utf8_next(ln, col);
  } else {
    auto is_id = [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == '$'; };
    if (col < ln.size() && is_id(static_cast<unsigned char>(ln[col]))) {
      while (col < ln.size() && is_id(static_cast<unsigned char>(ln[col]))) ++col;
    } else if (col < ln.size()) {
      col = utf8_next(ln, col);
    }
  }
  if (!inner && col < ln.size() && std::isspace(static_cast<unsigned char>(ln[col]))) {
    while (col < ln.size() && std::isspace(static_cast<unsigned char>(ln[col]))) ++col;
  }
  *r = row;
  *c = col;
}

bool Editor::op_word(char op, bool inner) {
  size_t ar = row_, ac = col_;
  size_t br = ar, bc = ac;
  if (inner) word_begin(&ar, &ac);
  br = ar;
  bc = ac;
  word_end(&br, &bc, inner);
  sel_on_ = true;
  sel_line_ = false;
  sel_row_ = ar;
  sel_col_ = ac;
  row_ = br;
  col_ = bc;
  if (op == 'd' || op == 'c') yank_sel(false, true);
  else yank_sel(false, false);
  if (op == 'c') {
    insert_rec_.clear();
    insert_from_ = 'c';
    mode_ = Mode::Insert;
  }
  return true;
}

void Editor::open_help() {
  help_top_ = 0;
  mode_ = Mode::Help;
  space_pending_ = false;
}

void Editor::draw_help() {
  if (mode_ != Mode::Help) return;
  Box b = tree_box(term_.rows(), term_.cols());
  if (b.w < 24 || b.h < 5) return;
  draw_box_frame(term_, b, " HELP ", kTheme.accent, kTheme.bg_dark);
  int n = 0;
  while (kHelp[n].icon) ++n;
  int cols = b.w >= 96 ? 3 : (b.w >= 64 ? 2 : 1);
  int inner_h = b.h - 2;
  int rows_need = (n + cols - 1) / cols;
  if (help_top_ > rows_need - inner_h) help_top_ = std::max(0, rows_need - inner_h);
  if (help_top_ < 0) help_top_ = 0;
  constexpr int kGap = 2;
  int col_w = 30;
  int fit = (b.w - 4 - kGap * (cols - 1)) / cols;
  if (fit < col_w) col_w = fit;
  if (col_w < 22) col_w = std::max(18, fit);
  int grid_w = col_w * cols + kGap * (cols - 1);
  int grid_h = std::min(inner_h, rows_need);
  int x0 = b.x + (b.w - grid_w) / 2;
  int y0 = b.y + 1 + (inner_h - grid_h) / 2;
  if (x0 < b.x + 1) x0 = b.x + 1;
  if (y0 < b.y + 1) y0 = b.y + 1;
  const Rgb bg = kTheme.bg_dark;
  for (int c = 0; c < cols; ++c) {
    for (int r = 0; r < grid_h; ++r) {
      int idx = (help_top_ + r) * cols + c;
      if (idx >= n) continue;
      const HelpItem& it = kHelp[idx];
      int x = x0 + c * (col_w + kGap);
      int y = y0 + r;
      clip_put(term_, y, x, 3, it.icon, kTheme.accent, bg, false);
      clip_put(term_, y, x + 3, 8, it.key, kTheme.accent, bg, false);
      int dw = col_w - 12;
      if (dw < 4) dw = 4;
      clip_put(term_, y, x + 12, dw, it.desc, kTheme.text_secondary, bg, false);
    }
  }
}

bool Editor::handle_help(int k) {
  if (k == Term::kKeyEsc || k == 'q' || k == 'h') {
    mode_ = Mode::Normal;
    sync_splash();
    return true;
  }
  if (k == Term::kKeyDown || k == 'j') {
    ++help_top_;
    return true;
  }
  if (k == Term::kKeyUp || k == 'k') {
    if (help_top_ > 0) --help_top_;
    return true;
  }
  if (k == Term::kKeyMouse) {
    Term::Mouse m;
    if (term_.last_mouse(&m) && (m.button == 64 || m.button == 65)) {
      if (m.button == 64) {
        if (help_top_ > 0) --help_top_;
      } else {
        ++help_top_;
      }
    }
    return true;
  }
  return true;
}

void Editor::open_bufs() {
  stash_buf();
  std::vector<FindHit> hits;
  for (const auto& s : bufs_) {
    FindHit h;
    h.kind = FindHit::File;
    h.path = s.buf.path();
    std::string name = h.path;
    auto sl = name.find_last_of('/');
    if (sl != std::string::npos) name = name.substr(sl + 1);
    if (name.empty()) name = "[no name]";
    if (s.buf.dirty()) name += " ";
    h.label = name;
    h.line = static_cast<int>(s.row) + 1;
    h.col = static_cast<int>(s.col);
    hits.push_back(std::move(h));
  }
  if (hits.empty()) {
    msg_ = "no buffers";
    return;
  }
  finder_.open_hits(Finder::Mode::Bufs, std::move(hits));
  find_sel_ = 0;
  find_top_ = 0;
  mode_ = Mode::Find;
}

bool Editor::open(const std::string& path) {
  std::string p = path;
  if (p.empty()) return true;
  if (is_compressed(p)) {
    msg_ = "compressed, not opened";
    return false;
  }
  for (size_t i = 0; i < bufs_.size(); ++i) {
    if (bufs_[i].buf.path() == p) {
      splash_ = false;
      return switch_buf(i);
    }
  }
  stash_buf();
  if (!buf_.load(p)) {
    struct stat st {};
    if (stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
      msg_ = "cannot open";
      return false;
    }
    buf_.new_file(p);
    msg_ = "cannot open";
  }
  row_ = col_ = 0;
  curswant_ = 0;
  top_ = 0;
  wrap_w_ = -1;
  splash_ = false;
  debug_log("open %s ft=%s lines=%zu", buf_.path().c_str(), buf_.filetype().c_str(),
            buf_.nlines());
  return true;
}

void Editor::new_scratch(bool stash) {
  if (stash) stash_buf();
  buf_.new_file("");
  row_ = col_ = 0;
  curswant_ = 0;
  top_ = 0;
  wrap_w_ = -1;
  want_scratch_ = true;
  splash_ = false;
}

int Editor::run() {
  while (!want_quit_) {
    timespec now {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    long disk_ms = (now.tv_sec - disk_t0_.tv_sec) * 1000L +
                   (now.tv_nsec - disk_t0_.tv_nsec) / 1000000L;
    if (disk_t0_.tv_sec == 0 || disk_ms >= 400) {
      disk_t0_ = now;
      if (mode_ != Mode::Insert && mode_ != Mode::Command && mode_ != Mode::Search &&
          mode_ != Mode::TreeInput && mode_ != Mode::Subst) {
        sync_from_disk();
      }
      if (mode_ == Mode::Tree) refresh_tree();
    }
    if (mode_ == Mode::Shell) pump_shell();
    bool was = agent_.busy();
    agent_.pump();
    if (was && !agent_.busy() && !agent_queue_.empty()) {
      agent_.draft() = std::move(agent_queue_);
      agent_queue_.clear();
      send_agent();
    }
    draw();
    int timeout = (mode_ == Mode::Shell || mode_ == Mode::Agent || agent_.busy()) ? 30 : 80;
    if (space_pending_ && mode_ == Mode::Normal) {
      timeout = 50;
      // Cancel the space leader after 300ms if no follow-up key arrives.
      timespec now {};
      clock_gettime(CLOCK_MONOTONIC, &now);
      long ms = (now.tv_sec - space_t0_.tv_sec) * 1000L +
                (now.tv_nsec - space_t0_.tv_nsec) / 1000000L;
      if (ms >= 300) space_pending_ = false;
    }
    int k = term_.read_key(timeout);
    if (k < 0) continue;  // EINTR / transient read
    if (k == 0) continue;
    if (splash_ && mode_ == Mode::Normal) {
      if (k == Term::kKeyMouse) continue;
      // Space is the leader: stay on splash, then e/f/p open the popup.
      if (k == ' ') {
        arm_space();
        continue;
      }
      if (k == ':' && !space_pending_) {
        mode_ = Mode::Command;
        cmd_.clear();
        continue;
      }
      if (!space_pending_) continue;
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
      case Mode::Diff:
        keep = handle_diff(k);
        break;
      case Mode::Search:
        keep = handle_command(k);
        break;
      case Mode::Help:
        keep = handle_help(k);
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
    top_ = 0;
    return;
  }
  if (row_ >= buf_.nlines()) row_ = buf_.nlines() - 1;
  const std::string& ln = buf_.line(row_);
  if (col_ > ln.size()) col_ = ln.size();
  if (mode_ == Mode::Normal && col_ > 0 && col_ == ln.size()) {
    col_ = utf8_prev(ln, col_);
  }

  int inner_h = text_inner_h();
  if (inner_h < 1) inner_h = 1;
  int vis = 0, xoff = 0;
  vis_at(row_, col_, &vis, &xoff);
  if (vis < top_) top_ = vis;
  if (vis >= top_ + inner_h) top_ = vis - inner_h + 1;
  if (top_ < 0) top_ = 0;
}

void Editor::draw() {
  term_.clear();
  const int rows = term_.rows();
  const int cols = term_.cols();
  for (int y = 0; y < rows; ++y) term_.fill_row(y, 0, cols, kTheme.bg_base);
  if (splash_ && mode_ == Mode::Normal) {
    draw_splash();
    draw_which_key();
    term_.present();
    return;
  }
  if (splash_) {
    draw_splash();
  } else if (split_) {
    int save_pane = pane_;
    pane_ = 0;
    wrap_w_ = -1;
    if (save_pane == 0)
      draw_buffer();
    else if (other_live_) {
      swap_with_other();
      draw_buffer();
      swap_with_other();
    }
    pane_ = 1;
    wrap_w_ = -1;
    if (save_pane == 1)
      draw_buffer();
    else if (other_live_) {
      swap_with_other();
      draw_buffer();
      swap_with_other();
    }
    pane_ = save_pane;
    wrap_w_ = -1;
    int mid = term_.cols() / 2;
    for (int y = text_top(); y < term_.rows() - kPadV - kFooter; ++y)
      term_.put(y, mid, U'│', kTheme.gray_dim, kTheme.bg_base);
  } else {
    draw_buffer();
  }
  if (!splash_) {
    draw_tabs();
    draw_pomo();
  }
  draw_footer();
  if (mode_ == Mode::Command || mode_ == Mode::Tree || mode_ == Mode::Find ||
      mode_ == Mode::Shell || mode_ == Mode::Agent || mode_ == Mode::Subst ||
      mode_ == Mode::Diff || mode_ == Mode::Search || mode_ == Mode::Help) {
    term_.dim();
  }
  draw_tree_popup();
  draw_yank_toast();
  draw_find_popup();
  draw_shell_popup();
  draw_agent();
  draw_subst();
  draw_diff();
  draw_help();
  draw_command_popup();
  draw_which_key();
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
  const char* hint = ":n new file   space e/p/f/k";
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
  int w = digits + 2;  // git bar + number + space
  if (w < 4) w = 4;
  return w;
}

int Editor::pane_x0() const {
  if (!split_ || pane_ == 0) return kPadH;
  return term_.cols() / 2 + 1;
}

int Editor::pane_cols() const {
  if (!split_) return term_.cols() - 2 * kPadH;
  int mid = term_.cols() / 2;
  if (pane_ == 0) return mid - kPadH - 1;
  int x = mid + 1;
  return term_.cols() - kPadH - x;
}

int Editor::text_x0() const { return pane_x0() + gutter_width(); }

int Editor::text_width() const {
  int w = pane_cols() - gutter_width();
  if (!split_ && mode_ == Mode::Agent) {
    int aw = term_.cols() / 2;
    if (aw < 24) aw = 24;
    w = term_.cols() - text_x0() - aw - kPadH - 1;
  }
  return w < 1 ? 1 : w;
}

int Editor::tabstop() const {
  int ts = buf_.indent().tabstop;
  return ts > 0 ? ts : 8;
}

int Editor::shiftwidth() const {
  int sw = buf_.indent().shiftwidth;
  return sw > 0 ? sw : tabstop();
}

int Editor::disp_col(const std::string& s, size_t byte_i) const {
  return display_width(s, byte_i, tabstop());
}

size_t Editor::byte_col(const std::string& s, int width) const {
  return byte_at_width(s, width, tabstop());
}

int Editor::cell_w(char32_t cp, int col) const {
  int ts = tabstop();
  if (cp == '\t' && ts > 0) return ts - (col % ts);
  return rune_width(cp);
}

int Editor::wrap_hang(const std::string& ln) const {
  int hang = line_indent(ln);
  if (buf_.filetype() != "markdown") return hang;
  size_t i = 0;
  while (i < ln.size() && (ln[i] == ' ' || ln[i] == '\t')) ++i;
  while (i < ln.size() && ln[i] == '>') {
    ++i;
    if (i < ln.size() && ln[i] == ' ') ++i;
  }
  if (i + 2 < ln.size() && ln[i] == '`' && ln[i + 1] == '`' && ln[i + 2] == '`') return 0;
  if (i < ln.size() && ln[i] == '#') {
    while (i < ln.size() && ln[i] == '#') ++i;
    if (i < ln.size() && (ln[i] == ' ' || ln[i] == '\t')) ++i;
    return disp_col(ln, i);
  }
  if (i < ln.size() && (ln[i] == '-' || ln[i] == '*' || ln[i] == '+') && i + 1 < ln.size() &&
      (ln[i + 1] == ' ' || ln[i + 1] == '\t')) {
    i += 2;
    if (i + 2 < ln.size() && ln[i] == '[' && ln[i + 2] == ']') i += 4;
    return disp_col(ln, i);
  }
  if (i < ln.size() && std::isdigit(static_cast<unsigned char>(ln[i]))) {
    size_t j = i;
    while (j < ln.size() && std::isdigit(static_cast<unsigned char>(ln[j]))) ++j;
    if (j < ln.size() && (ln[j] == '.' || ln[j] == ')') && j + 1 < ln.size() &&
        (ln[j + 1] == ' ' || ln[j + 1] == '\t')) {
      return disp_col(ln, j + 2);
    }
  }
  if (i < ln.size() && ln[i] == '|') return disp_col(ln, i + 1);
  return disp_col(ln, i);
}

std::vector<Editor::WrapSeg> Editor::wrap_line(size_t row, int width) const {
  std::vector<WrapSeg> segs;
  if (row >= buf_.nlines() || width < 1) return segs;
  const std::string& ln = buf_.line(row);
  int hang = wrap_hang(ln);
  if (buf_.filetype() == "markdown" && !ln.empty() && buf_.syn_at(row, 0) == Syn::Code) hang = 0;
  if (hang > width / 2) hang = width / 2;
  if (hang < 0) hang = 0;
  if (ln.empty()) {
    segs.push_back({row, 0, 0, 0, true});
    return segs;
  }
  size_t i = 0;
  bool first = true;
  while (i < ln.size()) {
    int colw = first ? 0 : hang;
    int avail = width - colw;
    if (avail < 1) avail = 1;
    size_t start = i;
    size_t last_brk = i;
    int w = 0;
    int brk_w = 0;
    while (i < ln.size()) {
      char32_t cp;
      size_t n = utf8_decode(ln.data() + i, ln.size() - i, &cp);
      if (!n) break;
      int rw = cell_w(cp, w);
      if (rw <= 0) {
        i += n;
        continue;
      }
      if (w + rw > avail && i > start) break;
      w += rw;
      i += n;
      bool brk = cp == U' ' || cp == U'\t';
      if (!brk && (is_cjk_punct(cp) || is_cjk(cp)) &&
          (buf_.filetype() != "markdown" || buf_.syn_at(row, start) != Syn::Code)) {
        brk = true;
      }
      if (brk) {
        last_brk = i;
        brk_w = w;
      }
    }
    if (last_brk > start && i < ln.size() && last_brk < i) {
      i = last_brk;
      w = brk_w;
    }
    if (i == start) {
      char32_t cp;
      size_t n = utf8_decode(ln.data() + i, ln.size() - i, &cp);
      if (!n) break;
      i += n;
    }
    segs.push_back({row, start, i, first ? 0 : hang, first});
    first = false;
  }
  if (segs.empty()) segs.push_back({row, 0, 0, 0, true});
  return segs;
}

void Editor::wrap_refresh() const {
  int width = text_width();
  if (width < 1) width = 1;
  if (wrap_w_ == width && wrap_indent_ == tabstop() && wrap_rev_ == buf_.rev() &&
      wrap_off_.size() == buf_.nlines() + 1)
    return;
  wrap_w_ = width;
  wrap_indent_ = tabstop();
  wrap_rev_ = buf_.rev();
  size_t n = buf_.nlines();
  wrap_ns_.assign(n, 1);
  wrap_off_.assign(n + 1, 0);
  int acc = 0;
  for (size_t r = 0; r < n; ++r) {
    auto segs = wrap_line(r, width);
    int ns = segs.empty() ? 1 : static_cast<int>(segs.size());
    wrap_ns_[r] = ns;
    wrap_off_[r] = acc;
    acc += ns;
  }
  wrap_off_[n] = acc;
}

void Editor::vis_at(size_t row, size_t col, int* vis, int* xoff) const {
  int width = text_width();
  if (width < 1) width = 1;
  wrap_refresh();
  int v = 0;
  size_t n = buf_.nlines();
  if (n == 0) {
    if (vis) *vis = 0;
    if (xoff) *xoff = 0;
    return;
  }
  if (row >= n) row = n - 1;
  v = wrap_off_[row];
  auto segs = wrap_line(row, width);
  if (segs.empty()) {
    if (vis) *vis = v;
    if (xoff) *xoff = 0;
    return;
  }
  size_t si = 0;
  for (size_t i = 0; i < segs.size(); ++i) {
    if (col >= segs[i].b0 && (col < segs[i].b1 || i + 1 == segs.size())) si = i;
  }
  const WrapSeg& s = segs[si];
  const std::string& ln = buf_.line(row);
  int local = 0;
  size_t bi = s.b0;
  while (bi < col && bi < s.b1 && bi < ln.size()) {
    char32_t cp;
    size_t nch = utf8_decode(ln.data() + bi, ln.size() - bi, &cp);
    if (!nch) break;
    local += cell_w(cp, local);
    bi += nch;
  }
  if (vis) *vis = v + static_cast<int>(si);
  if (xoff) *xoff = s.indent + local;
}

void Editor::pos_from_vis(int vis, int xoff, size_t* row, size_t* col) const {
  int width = text_width();
  if (width < 1) width = 1;
  if (vis < 0) vis = 0;
  wrap_refresh();
  size_t n = buf_.nlines();
  if (n == 0) {
    if (row) *row = 0;
    if (col) *col = 0;
    return;
  }
  for (size_t r = 0; r < n; ++r) {
    int ns = wrap_ns_[r];
    int v = wrap_off_[r];
    if (vis < v + ns) {
      auto segs = wrap_line(r, width);
      if (segs.empty()) segs.push_back({r, 0, 0, 0, true});
      size_t si = static_cast<size_t>(vis - v);
      if (si >= segs.size()) si = segs.size() - 1;
      const WrapSeg& s = segs[si];
      int want = xoff - s.indent;
      if (want < 0) want = 0;
      const std::string& ln = buf_.line(r);
      int w = 0;
      size_t bi = s.b0;
      while (bi < s.b1 && bi < ln.size()) {
        char32_t cp;
        size_t nch = utf8_decode(ln.data() + bi, ln.size() - bi, &cp);
        if (!nch) break;
        int rw = cell_w(cp, w);
        if (w + rw > want) break;
        w += rw;
        bi += nch;
      }
      if (row) *row = r;
      if (col) *col = bi;
      return;
    }
  }
  if (row) *row = n - 1;
  if (col) *col = buf_.line(n - 1).size();
}

int Editor::vis_count() const {
  wrap_refresh();
  return wrap_off_.empty() ? 0 : wrap_off_.back();
}

int Editor::vis_top_of(size_t row) const {
  wrap_refresh();
  size_t n = buf_.nlines();
  if (row > n) row = n;
  if (row >= wrap_off_.size()) return wrap_off_.empty() ? 0 : wrap_off_.back();
  return wrap_off_[row];
}

int Editor::line_indent(const std::string& s) const {
  int ts = tabstop();
  if (ts <= 0) return 0;
  int w = 0;
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == ' ') {
      ++w;
      ++i;
      continue;
    }
    if (c == '\t') {
      w += ts - (w % ts);
      ++i;
      continue;
    }
    break;
  }
  return w;
}

void Editor::set_indent(int w) {
  if (w != 2 && w != 8) return;
  IndentStyle s;
  if (w == 8) {
    s.tabstop = 8;
    s.shiftwidth = 8;
    s.expand = false;
  } else {
    s.tabstop = 2;
    s.shiftwidth = 2;
    s.expand = true;
  }
  buf_.set_indent(s);
  wrap_w_ = -1;
  set_curswant();
  msg_ = w == 2 ? "google indent" : "linux indent";
}

std::string indent_lead(const std::string& s) {
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  return s.substr(0, i);
}

void Editor::insert_indent_unit() {
  const IndentStyle& st = buf_.indent();
  if (!st.expand) {
    buf_.insert(row_, col_, U'\t');
    col_ += 1;
  } else {
    int n = shiftwidth();
    buf_.insert_str(row_, col_, std::string(static_cast<size_t>(n), ' '));
    col_ += static_cast<size_t>(n);
  }
  set_curswant();
}

void Editor::apply_auto_indent(const std::string& lead) {
  if (lead.empty()) return;
  buf_.insert_str(row_, 0, lead);
  col_ = lead.size();
  set_curswant();
}

std::string Editor::indent_unit() const {
  const IndentStyle& st = buf_.indent();
  if (!st.expand) return "\t";
  int n = shiftwidth();
  if (n < 1) n = 2;
  return std::string(static_cast<size_t>(n), ' ');
}

std::string Editor::code_lead(const std::string& s) const {
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '/') {
    i += 2;
    if (i < s.size() && s[i] == ' ') ++i;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  }
  return s.substr(0, i);
}

bool Editor::code_line_opens(const std::string& s) const {
  size_t i = s.size();
  while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t')) --i;
  if (i == 0) return false;
  char c = s[i - 1];
  if (c == '{' || c == '(' || c == '[' || c == ':') return true;
  if (buf_.filetype() != "rust") return false;
  size_t a = 0;
  while (a < i && (s[a] == ' ' || s[a] == '\t')) ++a;
  auto word = [&](const char* w) {
    size_t n = std::strlen(w);
    return i - a >= n && s.compare(a, n, w) == 0 &&
           (a + n == i || !std::isalnum(static_cast<unsigned char>(s[a + n])));
  };
  return word("else") || word("do");
}

bool Editor::code_line_closes(const std::string& s) const {
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  if (i >= s.size()) return false;
  char c = s[i];
  if (c == '}' || c == ')' || c == ']') return true;
  if (s.compare(i, 4, "else") == 0) return true;
  if (s.compare(i, 4, "case") == 0 || s.compare(i, 7, "default") == 0) return true;
  return false;
}

std::string Editor::next_code_indent(const std::string& prev) const {
  std::string lead = code_lead(prev);
  if (code_line_opens(prev)) lead += indent_unit();
  return lead;
}

bool Editor::insert_newline() {
  const std::string ln = buf_.line(row_);
  bool code = is_code_ft(buf_.filetype());
  std::string rest = col_ < ln.size() ? ln.substr(col_) : "";
  std::string lead;
  if (code && !rest.empty() && code_line_closes(rest))
    lead = indent_lead(ln);
  else if (code)
    lead = next_code_indent(ln.substr(0, col_));
  else
    lead = indent_lead(ln);
  bool split_braces = false;
  if (code && col_ > 0 && col_ < ln.size()) {
    char a = ln[col_ - 1];
    char b = ln[col_];
    split_braces = (a == '{' && b == '}') || (a == '(' && b == ')') || (a == '[' && b == ']');
  }
  buf_.split(row_, col_);
  row_ += 1;
  col_ = 0;
  apply_auto_indent(lead);
  if (split_braces) {
    std::string closer = indent_lead(ln);
    buf_.split(row_, col_);
    row_ += 1;
    col_ = 0;
    apply_auto_indent(closer);
    row_ -= 1;
    col_ = lead.size();
    set_curswant();
  }
  return true;
}

bool Editor::insert_pair(char32_t k) {
  if (!is_code_ft(buf_.filetype())) return false;
  if (col_ > 0) {
    Syn s = buf_.syn_at(row_, col_ - 1);
    if (s == Syn::Comment || s == Syn::String) return false;
  }
  const char* close = nullptr;
  if (k == '(') close = ")";
  else if (k == '[') close = "]";
  else if (k == '{') close = "}";
  else if (k == '"') close = "\"";
  else if (k == '\'') {
    if (buf_.filetype() == "rust") return false;
    close = "'";
  }
  if (!close) return false;
  const std::string& ln = buf_.line(row_);
  if (col_ < ln.size()) {
    unsigned char n = static_cast<unsigned char>(ln[col_]);
    if (std::isalnum(n) || n == '_') return false;
  }
  if ((k == '"' || k == '\'') && col_ > 0) {
    unsigned char p = static_cast<unsigned char>(ln[col_ - 1]);
    if (std::isalnum(p) || p == '_') return false;
  }
  buf_.insert(row_, col_, k);
  char enc[4];
  col_ += utf8_encode(k, enc);
  buf_.insert_str(row_, col_, close);
  set_curswant();
  return true;
}

bool Editor::skip_close(char32_t k) {
  if (!is_code_ft(buf_.filetype())) return false;
  if (k != ')' && k != ']' && k != '}' && k != '"' && k != '\'') return false;
  const std::string& ln = buf_.line(row_);
  if (col_ >= ln.size() || ln[col_] != static_cast<char>(k)) return false;
  col_ += 1;
  set_curswant();
  return true;
}

bool Editor::toggle_comment() {
  const bool hash = buf_.filetype() == "make";
  if (!is_code_ft(buf_.filetype()) && !hash) {
    msg_ = "no comments";
    return true;
  }
  const char* mark = hash ? "# " : "// ";
  const size_t mark_n = hash ? 2 : 3;
  remember_change('g');
  snapshot();
  size_t a = row_, b = row_;
  if (sel_on_) {
    size_t ac, bc;
    sel_bounds(&a, &ac, &b, &bc);
  }
  auto is_cmt = [&](const std::string& ln, size_t i) {
    if (hash) return i < ln.size() && ln[i] == '#';
    return i + 1 < ln.size() && ln[i] == '/' && ln[i + 1] == '/';
  };
  bool all_cmt = true;
  for (size_t r = a; r <= b && r < buf_.nlines(); ++r) {
    const std::string& ln = buf_.line(r);
    size_t i = 0;
    while (i < ln.size() && (ln[i] == ' ' || ln[i] == '\t')) ++i;
    if (i == ln.size()) continue;
    if (!is_cmt(ln, i)) {
      all_cmt = false;
      break;
    }
  }
  for (size_t r = a; r <= b && r < buf_.nlines(); ++r) {
    std::string ln = buf_.line(r);
    size_t i = 0;
    while (i < ln.size() && (ln[i] == ' ' || ln[i] == '\t')) ++i;
    if (i == ln.size()) continue;
    if (all_cmt) {
      if (is_cmt(ln, i)) {
        size_t n = hash ? 1 : 2;
        if (i + n < ln.size() && ln[i + n] == ' ') ++n;
        ln.erase(i, n);
        buf_.set_line(r, std::move(ln));
      }
    } else {
      ln.insert(i, mark);
      buf_.set_line(r, std::move(ln));
    }
  }
  const size_t delta = mark_n;
  if (sel_on_) {
    if (all_cmt) {
      if (sel_col_ >= delta) sel_col_ -= delta;
      if (col_ >= delta) col_ -= delta;
    } else {
      sel_col_ += delta;
      col_ += delta;
    }
  } else {
    if (all_cmt) {
      if (col_ >= delta) col_ -= delta;
    } else {
      col_ += delta;
    }
  }
  set_curswant();
  return true;
}

bool Editor::toggle_case() {
  if (buf_.binary()) {
    msg_ = "binary";
    return true;
  }
  remember_change('~');
  snapshot();
  if (sel_on_) {
    size_t ar, ac, br, bc;
    sel_bounds(&ar, &ac, &br, &bc);
    for (size_t r = ar; r <= br && r < buf_.nlines(); ++r) {
      std::string ln = buf_.line(r);
      size_t a = r == ar ? ac : 0;
      size_t b = r == br ? bc : ln.size();
      if (a > ln.size()) a = ln.size();
      if (b > ln.size()) b = ln.size();
      std::string out = ln.substr(0, a);
      size_t i = a;
      while (i < b) {
        char32_t cp;
        size_t n = utf8_decode(ln.data() + i, ln.size() - i, &cp);
        if (!n) break;
        char enc[4];
        size_t en = utf8_encode(flip_ascii_case(cp), enc);
        out.append(enc, en);
        i += n;
      }
      out.append(ln, b, std::string::npos);
      buf_.set_line(r, std::move(out));
    }
    row_ = ar;
    col_ = ac;
    clear_sel();
    set_curswant();
    return true;
  }
  int n = repeat();
  count_ = 0;
  for (int i = 0; i < n; ++i) {
    if (row_ >= buf_.nlines()) break;
    const std::string& ln = buf_.line(row_);
    if (col_ >= ln.size()) break;
    char32_t cp;
    size_t nch = utf8_decode(ln.data() + col_, ln.size() - col_, &cp);
    if (!nch) break;
    char32_t f = flip_ascii_case(cp);
    if (f != cp) {
      std::string s = ln;
      s.erase(col_, nch);
      char enc[4];
      size_t en = utf8_encode(f, enc);
      s.insert(col_, enc, en);
      buf_.set_line(row_, std::move(s));
      col_ += en;
    } else {
      col_ += nch;
    }
  }
  const std::string& ln = buf_.line(row_);
  if (mode_ == Mode::Normal && col_ > 0 && col_ == ln.size()) col_ = utf8_prev(ln, col_);
  set_curswant();
  return true;
}

void Editor::sync_from_disk() {
  auto try_load = [](Buffer& b, size_t* row, size_t* col) {
    if (b.path().empty() || b.dirty() || !b.disk_changed()) return false;
    std::string p = b.path();
    bool bin = b.binary();
    if (!b.load(p, bin)) return false;
    if (*row >= b.nlines()) *row = b.nlines() ? b.nlines() - 1 : 0;
    if (*col > b.line(*row).size()) *col = b.line(*row).size();
    return true;
  };
  bool any = try_load(buf_, &row_, &col_);
  if (split_ && other_live_) any = try_load(other_.buf, &other_.row, &other_.col) || any;
  for (auto& s : bufs_) any = try_load(s.buf, &s.row, &s.col) || any;
  if (any) {
    wrap_w_ = -1;
    git_rev_ = static_cast<uint64_t>(-1);
    disk_note_.clear();
  }
  if (buf_.dirty() && buf_.disk_changed())
    disk_note_ = "file changed on disk";
  else if (!buf_.dirty())
    disk_note_.clear();
}

void Editor::refresh_tree() {
  if (tree_.root().empty()) return;
  std::string keep;
  if (!tree_.empty() && tree_sel_ < tree_.size()) keep = tree_.row(tree_sel_).node->path;
  tree_.refresh();
  if (!keep.empty()) {
    int idx = tree_.index_of(keep);
    if (idx >= 0) tree_sel_ = static_cast<size_t>(idx);
  }
  if (tree_sel_ >= tree_.size() && !tree_.empty()) tree_sel_ = tree_.size() - 1;
}

bool Editor::outdent_backspace() {
  int sw = shiftwidth();
  if (sw <= 0 || col_ == 0) return false;
  const std::string& ln = buf_.line(row_);
  if (col_ > ln.size()) return false;
  for (size_t i = 0; i < col_; ++i) {
    if (ln[i] != ' ' && ln[i] != '\t') return false;
  }
  if (ln[col_ - 1] == '\t') {
    buf_.backspace(&row_, &col_);
    set_curswant();
    return true;
  }
  int w = disp_col(ln, col_);
  int dest = ((w - 1) / sw) * sw;
  if (dest < 0) dest = 0;
  while (col_ > 0 && disp_col(buf_.line(row_), col_) > dest) buf_.backspace(&row_, &col_);
  set_curswant();
  return true;
}

int Editor::active_indent() const {
  if (shiftwidth() <= 0 || buf_.nlines() == 0) return 0;
  int cur = line_indent(buf_.line(row_));
  if (cur > 0) return cur;
  for (size_t r = row_; r + 1 < buf_.nlines(); ++r) {
    int w = line_indent(buf_.line(r + 1));
    if (w > 0) return w;
    if (!buf_.line(r + 1).empty()) break;
  }
  return 0;
}

void Editor::draw_buffer() {
  int inner_h = text_inner_h();
  int gw = gutter_width();
  int x0 = text_x0();
  int inner_w = text_width();
  if (inner_h < 1 || inner_w < 1) return;
  int y0 = text_top();
  int active = active_indent();
  size_t r = 0;
  int skip = top_;
  while (skip > 0 && r < buf_.nlines()) {
    auto segs = wrap_line(r, inner_w);
    int ns = segs.empty() ? 1 : static_cast<int>(segs.size());
    if (skip >= ns) {
      skip -= ns;
      ++r;
      continue;
    }
    break;
  }
  int drawn = 0;
  while (drawn < inner_h) {
    int y = y0 + drawn;
    int gx = pane_x0();
    term_.fill_row(y, gx, gw, kTheme.bg_base);
    term_.fill_row(y, x0, inner_w, kTheme.bg_base);
    if (r >= buf_.nlines()) {
      ++drawn;
      continue;
    }
    auto segs = wrap_line(r, inner_w);
    if (segs.empty()) segs.push_back({r, 0, 0, 0, true});
    int si = skip;
    skip = 0;
    for (; si < static_cast<int>(segs.size()) && drawn < inner_h; ++si, ++drawn) {
      y = y0 + drawn;
      Rgb line_bg = (r == row_) ? kTheme.bg_raised : kTheme.bg_base;
      int gx = pane_x0();
      term_.fill_row(y, gx, gw, line_bg);
      term_.fill_row(y, x0, inner_w, line_bg);
      const WrapSeg& s = segs[static_cast<size_t>(si)];
      Rgb gutter_bg = line_bg;
      if (s.first) {
        char mark = git_mark(r);
        Rgb bar_fg = gutter_bg;
        if (mark == '+') bar_fg = kTheme.success;
        else if (mark == '~')
          bar_fg = {210, 160, 70};
        else if (mark == '-')
          bar_fg = kTheme.error;
        char num[24];
        std::snprintf(num, sizeof(num), "%zu", r + 1);
        int pad = (gw - 2) - static_cast<int>(std::strlen(num));
        if (pad < 0) pad = 0;
        Rgb nfg = (r == row_) ? kTheme.text_secondary : kTheme.gray_dim;
        term_.put(y, gx, mark == ' ' ? U' ' : U'▎', bar_fg, gutter_bg);
        term_.put_str(y, gx + 1 + pad, num, nfg, gutter_bg);
      } else if (git_mark(r) != ' ') {
        char mark = git_mark(r);
        Rgb bar_fg = kTheme.success;
        if (mark == '~') bar_fg = {210, 160, 70};
        else if (mark == '-')
          bar_fg = kTheme.error;
        term_.put(y, gx, U'▎', bar_fg, gutter_bg);
      }
      const std::string& ln = buf_.line(r);
      std::vector<size_t> hits;
      if (!search_.empty()) collect_search_hits(r, ln, &hits);
      auto in_hit = [&](size_t bi, bool* cur_hit) {
        *cur_hit = false;
        for (size_t at : hits) {
          if (bi >= at && bi < at + search_.size()) {
            *cur_hit = r == hl_row_ && at == hl_col_;
            return true;
          }
        }
        return false;
      };
      int ind = line_indent(ln);
      int abs_x = 0;
      size_t pre = 0;
      while (pre < s.b0 && pre < ln.size()) {
        char32_t cp;
        size_t n = utf8_decode(ln.data() + pre, ln.size() - pre, &cp);
        if (!n) break;
        abs_x += cell_w(cp, abs_x);
        pre += n;
      }
      int cx = s.indent;
      size_t bi = s.b0;
      while (cx < inner_w && bi < s.b1 && bi < ln.size()) {
        char32_t cp;
        size_t n = utf8_decode(ln.data() + bi, ln.size() - bi, &cp);
        if (!n) break;
        int rw = cell_w(cp, abs_x);
        if (rw <= 0) {
          bi += n;
          continue;
        }
        if (cx + rw > inner_w) break;
        bool hi = sel_covers(r, bi);
        bool cur_hit = false;
        bool word = !hi && in_hit(bi, &cur_hit);
        Rgb bg = hi ? kTheme.bg_sel : (word && cur_hit) ? match_cur_bg()
                                     : word              ? match_bg()
                                                         : (r == row_ ? kTheme.bg_raised : kTheme.bg_base);
        Syn syn = buf_.syn_at(r, bi);
        Rgb fg = syn_color(syn);
        bool bold = syn_bold(syn);
        char32_t draw = cp == '\t' ? U' ' : cp;
        bool ws = cp == ' ' || cp == '\t';
        for (int k = 0; k < rw && cx + k < inner_w; ++k) {
          int col = abs_x + k;
          char32_t ch = k == 0 ? draw : (cp == '\t' || cp == ' ' ? U' ' : 0);
          Rgb cell_fg = fg;
          bool cell_bold = bold;
          int sw = shiftwidth();
          if (ws && sw > 0 && col < ind && col % sw == 0) {
            ch = U'│';
            cell_fg = (active > 0 && col + sw == active) ? kTheme.text_secondary
                                                         : kTheme.gray_dim;
            cell_bold = false;
          }
          term_.put(y, x0 + cx + k, ch, cell_fg, bg, false, cell_bold);
        }
        cx += rw;
        abs_x += rw;
        bi += n;
      }
    }
    ++r;
  }
}

void Editor::draw_footer() {
  const int cols = term_.cols();
  const int y = term_.rows() - kPadV - kFooter;
  if (y < 0) return;
  term_.fill_row(y, 0, cols, kTheme.bg_dark);

  const char* m = "";  // normal
  if (mode_ == Mode::Insert) m = "";
  else if (mode_ == Mode::Command)
    m = "";
  else if (mode_ == Mode::TreeInput)
    m = "";
  else if (mode_ == Mode::Find) {
    if (finder_.mode() == Finder::Mode::Files) m = "󰈞";
    else if (finder_.mode() == Finder::Mode::Tags)
      m = "󰓻";
    else if (finder_.mode() == Finder::Mode::Bufs)
      m = "󰈔";
    else if (finder_.mode() == Finder::Mode::Outline)
      m = "󰈙";
    else if (finder_.mode() == Finder::Mode::Complete)
      m = "󰏪";
    else
      m = "󰍉";
  } else if (mode_ == Mode::Tree)
    m = "";
  else if (mode_ == Mode::Shell)
    m = "";
  else if (mode_ == Mode::Agent)
    m = "󰚩";
  else if (mode_ == Mode::Diff)
    m = "";
  else if (mode_ == Mode::Search)
    m = "󰍉";
  else if (mode_ == Mode::Subst)
    m = "󰛔";
  else if (mode_ == Mode::Help)
    m = "󰋖";
  const char* ft = file_icon(buf_.path(), false, false);
  char indent[24];
  if (buf_.indent().expand) {
    std::snprintf(indent, sizeof(indent), "Space-%d", shiftwidth());
  } else {
    std::snprintf(indent, sizeof(indent), "Tab-%d", tabstop());
  }
  std::string name;
  if (!buf_.path().empty()) {
    auto sl = buf_.path().find_last_of('/');
    name = sl == std::string::npos ? buf_.path() : buf_.path().substr(sl + 1);
  } else {
    name = "[no name]";
  }
  const char* dirty = buf_.dirty() ? "" : "";
  Rgb dirty_fg = buf_.dirty() ? kTheme.accent : kTheme.success;
  bool git_dirty = false;
  char mid[512];
  int line1 = static_cast<int>(row_) + 1;
  int col1 = disp_col(buf_.line(row_), col_) + 1;
  std::snprintf(mid, sizeof(mid), "  %s  %s  %d:%d  %s", name.c_str(), ft, line1, col1, indent);

  std::string git;
  {
    std::string br = diff_.branch();
    if (!br.empty()) {
      refresh_git();
      for (char m : git_marks_) {
        if (m != ' ') {
          git_dirty = true;
          break;
        }
      }
      git = std::string("   ") + br;
      if (git_dirty) git += " ●";
    }
  }
  std::string right;
  if (!msg_.empty() && mode_ != Mode::Command && mode_ != Mode::Find) {
    right = " " + msg_ + " ";
  } else if (!disk_note_.empty() && mode_ != Mode::Command && mode_ != Mode::Find) {
    right = " " + disk_note_ + " ";
  } else {
    time_t now = time(nullptr);
    struct tm tm {};
    localtime_r(&now, &tm);
    char clk[16];
    std::strftime(clk, sizeof(clk), "%H:%M:%S", &tm);
    char rss[32] = "";
    FILE* f = std::fopen("/proc/self/status", "r");
    if (f) {
      char line[128];
      while (std::fgets(line, sizeof(line), f)) {
        if (std::strncmp(line, "VmRSS:", 6) != 0) continue;
        unsigned long kb = 0;
        if (std::sscanf(line + 6, "%lu", &kb) == 1)
          std::snprintf(rss, sizeof(rss), "  󰍛 %.2f KiB", static_cast<double>(kb));
        break;
      }
      std::fclose(f);
    }
    right = git + "  " + clk + rss + " ";
  }
  int x = kPadH;
  std::string mode_s = std::string(" ") + m + "  ";
  term_.put_str(y, x, mode_s, kTheme.text_secondary, kTheme.bg_dark);
  x += display_width(mode_s, mode_s.size());
  term_.put_str(y, x, dirty, dirty_fg, kTheme.bg_dark);
  x += display_width(dirty, std::strlen(dirty));
  term_.put_str(y, x, mid, kTheme.text_secondary, kTheme.bg_dark);
  int rw = display_width(right, right.size());
  int rx = cols - kPadH - rw;
  if (rx < kPadH) rx = kPadH;
  term_.put_str(y, rx, right, kTheme.text_secondary, kTheme.bg_dark);

  draw_run_bar(term_, y + 1);
}

void Editor::draw_command_popup() {
  if (mode_ != Mode::Command && mode_ != Mode::Search) return;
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

  std::string inner_s;
  if (save_ask_pending_) {
    if (!buf_.path().empty()) {
      auto sl = buf_.path().find_last_of('/');
      std::string name = sl == std::string::npos ? buf_.path() : buf_.path().substr(sl + 1);
      inner_s = " Save changes to " + name + "? [y/n]";
    } else {
      inner_s = " Save this untitled file? [y/n]";
    }
  } else if (name_pending_) {
    inner_s = " Plz name the file (enter) > ";
    inner_s += cmd_;
  } else if (mode_ == Mode::Search) {
    inner_s = std::string(kCmdPrefix) + cmd_;
  } else {
    inner_s = std::string(kCmdPrefix) + cmd_;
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
  if (mode_ != Mode::Tree && mode_ != Mode::TreeInput) return;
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
  std::string title = " FILESYSTEM " + leaf + " ";
  clip_put(term_, b.y, tx, inner_w, title, kTheme.accent, bg, false);
  clip_put(term_, b.y + 1, tx, inner_w, root, kTheme.gray_dim, bg, false);

  if (tree_sel_ < static_cast<size_t>(tree_top_)) tree_top_ = static_cast<int>(tree_sel_);
  if (static_cast<int>(tree_sel_) >= tree_top_ + inner_h)
    tree_top_ = static_cast<int>(tree_sel_) - inner_h + 1;
  if (tree_top_ < 0) tree_top_ = 0;

  auto icon_for = [](const TreeNode* n) { return file_icon(n->path, n->is_dir, n->expanded); };

  auto guides = [](const TreeRow& r) {
    std::string line;
    for (int d = 0; d < r.depth; ++d) {
      bool last_here = (r.last_mask & (1u << d)) != 0;
      if (d + 1 == r.depth) line += last_here ? "└ " : "│ ";
      else line += last_here ? "  " : "│ ";
    }
    return line;
  };
  auto put_row = [&](int y, const std::string& prefix, const std::string& node, Rgb fg, bool chip) {
    std::string full = prefix + node;
    if (tree_left_ > 0) {
      size_t skip = byte_at_width(full, tree_left_);
      full = full.substr(skip);
      clip_put(term_, y, tx, inner_w, full, fg, bg, false);
      return;
    }
    if (!chip) {
      clip_put(term_, y, tx, inner_w, full, fg, bg, false);
      return;
    }
    int pw = display_width(prefix, prefix.size());
    if (pw > inner_w) pw = inner_w;
    if (pw > 0) clip_put(term_, y, tx, pw, prefix, kTheme.gray_dim, bg, false);
    int nw = inner_w - pw;
    if (nw > 0) draw_sel_chip(term_, y, tx + pw, nw, node, fg, bg);
  };
  int extra = (mode_ == Mode::TreeInput && !tree_rename_) ? 1 : 0;
  for (int i = 0; i < inner_h; ++i) {
    int vis = tree_top_ + i;
    int y = b.y + 2 + i;
    size_t idx = static_cast<size_t>(vis);
    bool add_row = false;
    if (extra) {
      int add_at = static_cast<int>(tree_sel_) + 1;
      if (vis == add_at) add_row = true;
      else if (vis > add_at) idx = static_cast<size_t>(vis - 1);
    }
    if (add_row) {
      if (tree_sel_ >= tree_.size()) continue;
      const TreeRow& r = tree_.row(tree_sel_);
      int depth = r.depth + (r.node->is_dir ? 1 : 0);
      std::string prefix;
      for (int d = 0; d < depth; ++d) prefix += (d + 1 == depth) ? "└ " : "│ ";
      std::string node = std::string("󰈙 ") + tree_input_ + "▏";
      put_row(y, prefix, node, kTheme.text_primary, true);
      continue;
    }
    if (idx >= tree_.size()) continue;
    const TreeRow& r = tree_.row(idx);
    bool renaming = mode_ == Mode::TreeInput && tree_rename_ && idx == tree_sel_;
    bool sel = idx == tree_sel_ && extra == 0;
    std::string prefix = guides(r);
    std::string node = std::string(icon_for(r.node)) + " ";
    if (renaming) {
      node += tree_input_;
      node += "▏";
    } else {
      node += r.node->name;
      if (!buf_.path().empty() && buf_.path() == r.node->path) node += "  ●";
    }
    bool hidden = !r.node->name.empty() && r.node->name[0] == '.';
    Rgb name_fg = hidden ? kTheme.gray_dim : r.node->is_dir ? kTheme.accent : kTheme.text_secondary;
    if (sel || renaming) name_fg = kTheme.text_primary;
    put_row(y, prefix, node, name_fg, sel || renaming);
  }
}

void Editor::draw_yank_toast() {
  if (yank_toast_.empty()) return;
  timespec now {};
  clock_gettime(CLOCK_MONOTONIC, &now);
  long ms = (now.tv_sec - yank_toast_ts_.tv_sec) * 1000L +
            (now.tv_nsec - yank_toast_ts_.tv_nsec) / 1000000L;
  if (!tree_del_pending_ && ms > 800) {
    yank_toast_.clear();
    return;
  }
  Box tree = tree_box(term_.rows(), term_.cols());
  if (tree.w < 4) return;
  std::string line = tree_del_pending_ ? " DELETE: " + yank_toast_ : " PATH: " + yank_toast_;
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
  find_pair_boxes(rows, cols, &list, &content, finder_.mode() == Finder::Mode::Buffer);
  query = find_query_box(rows, cols);
  if (finder_.mode() == Finder::Mode::Tags || finder_.mode() == Finder::Mode::Bufs ||
      finder_.mode() == Finder::Mode::Outline || finder_.mode() == Finder::Mode::Complete) {
    int bottom = rows - kPadV - kFooter;
    list.h = bottom - list.y;
    content.h = list.h;
  }
  if (query.w < 4) return;

  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  const Rgb fg = kTheme.text_primary;

  constexpr int kPad = 2;
  if (list.h >= 3 && list.w >= 6) {
    const char* list_title = finder_.mode() == Finder::Mode::Files ? " FILES "
                           : finder_.mode() == Finder::Mode::Bufs  ? " BUFFERS "
                           : finder_.mode() == Finder::Mode::Outline ? " OUTLINE "
                           : finder_.mode() == Finder::Mode::Complete ? " COMPLETE "
                                                                   : " MATCHES ";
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
      Rgb row_bg = bg;
      if (idx >= finder_.size()) continue;
      const FindHit& h = finder_.hit(idx);
      std::string line = h.label;
      if (finder_.mode() != Finder::Mode::Buffer)
        line = std::string(file_icon(h.path, false, false)) + " " + h.label;
      bool hidden = false;
      auto sl = h.label.find_last_of('/');
      std::string base = sl == std::string::npos ? h.label : h.label.substr(sl + 1);
      if (!base.empty() && base[0] == '.') hidden = true;
      Rgb row_fg = hidden ? kTheme.gray_dim : kTheme.text_secondary;
      if (sel) row_fg = kTheme.text_primary;
      bool word_in_label = finder_.mode() == Finder::Mode::Buffer && h.len > 0;
      if (word_in_label) {
        size_t col = 0;
        size_t lead = 0;
        while (lead < h.preview.size() && (h.preview[lead] == ' ' || h.preview[lead] == '\t'))
          ++lead;
        col = (static_cast<size_t>(h.col) >= lead) ? static_cast<size_t>(h.col) - lead : 0;
        auto sp = line.find("  ");
        if (sp != std::string::npos) col += sp + 2;
        put_match_span(term_, y, tx, inner_w, line, col, static_cast<size_t>(h.len), row_fg, row_bg);
      } else if (sel && finder_.mode() != Finder::Mode::Buffer &&
                 finder_.mode() != Finder::Mode::Words) {
        draw_sel_chip(term_, y, tx, inner_w, line, row_fg, row_bg);
      } else {
        clip_put(term_, y, tx, inner_w, line, row_fg, row_bg, false);
      }
    }
  }

  if (content.h >= 3 && content.w >= 6) {
    draw_box_frame(term_, content, " PREVIEW ", border, bg);
    const int tx = content.x + 1 + kPad;
    const int inner_w = content.w - 2 - kPad;
    const int inner_h = content.h - 2;
    if (!finder_.empty() && find_sel_ < finder_.size() && inner_w > 0) {
      const FindHit& h = finder_.hit(find_sel_);
      if (find_preview_sel_ != find_sel_) {
        find_preview_off_ = 0;
        find_preview_sel_ = find_sel_;
      }
      int start = (h.line > 0 ? std::max(1, h.line - inner_h / 2) : 1) + find_preview_off_;
      if (start < 1) start = 1;
      auto lines = file_slice(h.path, start + inner_h / 2, inner_h);
      for (int i = 0; i < inner_h && i < static_cast<int>(lines.size()); ++i) {
        int lineno = start + i;
        bool here = h.line > 0 && lineno == h.line;
        Rgb row_bg = bg;
        Rgb row_fg = kTheme.text_secondary;
        if (here && h.len > 0) {
          put_match_span(term_, content.y + 1 + i, tx, inner_w, lines[static_cast<size_t>(i)],
                         static_cast<size_t>(h.col), static_cast<size_t>(h.len), row_fg, row_bg);
        } else {
          clip_put(term_, content.y + 1 + i, tx, inner_w, lines[static_cast<size_t>(i)], row_fg,
                   row_bg, false);
        }
      }
    }
  }

  if (finder_.mode() != Finder::Mode::Tags && finder_.mode() != Finder::Mode::Bufs) {
  draw_box_frame(term_, query, nullptr, border, bg);
  std::string inner_s = std::string(kCmdPrefix) + finder_.query();
  int inner = query.w - 2;
  int dw = display_width(inner_s, inner_s.size());
  if (dw > inner) {
    size_t start = byte_at_width(inner_s, dw - inner);
    inner_s = inner_s.substr(start);
    inner_s.resize(byte_at_width(inner_s, inner));
  }
  term_.put_str(query.y + 1, query.x + 1, inner_s, fg, bg);
  }
}

void Editor::draw_shell_popup() {
  if (mode_ != Mode::Shell) return;
  Box b;
  int tx, ty, inner_w, inner_h;
  shell_inner(term_.rows(), term_.cols(), &b, &tx, &ty, &inner_w, &inner_h);
  if (b.w < 8 || b.h < 5) return;
  const Rgb bar = kTheme.bg_raised;
  const Rgb border = kTheme.accent;
  if (shell_.rows() != inner_h || shell_.cols() != inner_w) shell_.resize(inner_h, inner_w);

  draw_shell_rail(term_, b.y, b.x, b.w, border, bar, true);
  auto rail_put = [&](int* x, const std::string& s, Rgb fg, Rgb chip) {
    int w = display_width(s, s.size());
    if (*x + w >= b.x + b.w - 1) return;
    clip_put(term_, b.y, *x, w, s, fg, chip, false);
    *x += w;
  };
  int px = b.x + 2;
  rail_put(&px, "  TERM ", border, bar);
  const char* sh = std::getenv("SHELL");
  if (!sh || !sh[0]) sh = "/bin/sh";
  const char* slash = std::strrchr(sh, '/');
  std::string shn = slash ? slash + 1 : sh;
  const char* sh_icon = "";
  if (shn == "bash") sh_icon = "";
  else if (shn == "zsh") sh_icon = "";
  else if (shn == "fish") sh_icon = "󰈺";
  else if (shn == "nu" || shn == "nushell") sh_icon = "";
  rail_put(&px, std::string(" ") + sh_icon + " " + shn + " ", kTheme.text_secondary, bar);
  if (shell_sel_ay_ >= 0) rail_put(&px, "  ", border, bar);

  int by = b.y + b.h - 1;
  draw_shell_rail(term_, by, b.x, b.w, border, bar, false);
  int bx = b.x + 2;
  auto foot_put = [&](const std::string& s, Rgb fg) {
    int w = display_width(s, s.size());
    if (bx + w >= b.x + b.w - 1) return;
    clip_put(term_, by, bx, w, s, fg, bar, false);
    bx += w;
  };
  foot_put("  copy ", kTheme.text_secondary);
  foot_put("  paste ", kTheme.text_secondary);
  foot_put("  exit ", kTheme.gray_dim);
  if (shell_.scroll() > 0) {
    const std::string up = "  ";
    int uw = display_width(up, up.size());
    int ux = b.x + b.w - 2 - uw;
    if (ux > bx) clip_put(term_, by, ux, uw, up, border, bar, false);
  }

  for (int y = 0; y < inner_h; ++y) {
    for (int x = 0; x < inner_w; ++x) {
      const Shell::Cell& c = shell_.at(y, x);
      bool hi = shell_sel_hit(y, x, shell_sel_ay_, shell_sel_ax_, shell_sel_by_, shell_sel_bx_);
      Rgb cell_bg = hi ? kTheme.bg_sel : c.bg;
      term_.put(ty + y, tx + x, c.ch ? c.ch : U' ', c.fg, cell_bg);
    }
  }
}

void Editor::open_shell() {
  space_pending_ = false;
  Box b;
  int tx, ty, inner_w, inner_h;
  shell_inner(term_.rows(), term_.cols(), &b, &tx, &ty, &inner_w, &inner_h);
  inner_w = std::max(8, inner_w);
  inner_h = std::max(4, inner_h);
  if (!shell_.start(inner_h, inner_w)) {
    msg_ = "cannot start shell";
    return;
  }
  shell_sel_ay_ = -1;
  shell_drag_ = false;
  term_.mouse_tracking(true);
  term_.mouse_any_event(true);
  mode_ = Mode::Shell;
}

void Editor::close_shell() {
  if (shell_.alive()) shell_.stop();
  if (mode_ == Mode::Shell) {
    shell_sel_ay_ = -1;
    shell_drag_ = false;
    term_.mouse_any_event(false);
    term_.mouse_tracking(true);
    mode_ = Mode::Normal;
    sync_splash();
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

void Editor::draw_agent() {
  if (mode_ != Mode::Agent) return;
  Box reply, prompt;
  agent_boxes(term_.rows(), term_.cols(), &reply, &prompt);
  if (reply.w < 10 || reply.h < 3) return;
  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  const bool waiting = agent_.busy();
  draw_box_frame(term_, reply, " COAI ", border, bg);
  draw_box_frame(term_, prompt, nullptr, border, bg);
  if (waiting) draw_agent_wait(term_, reply.y, reply.x + 2 + 6, bg);
  {
    char tok[32];
    std::snprintf(tok, sizeof(tok), " Token: %.2f k ", agent_.tokens() / 1000.0);
    int tw = display_width(tok, std::strlen(tok));
    int tx = reply.x + reply.w - 2 - tw;
    int min_x = reply.x + 2 + 6;
    if (waiting) min_x += 7;
    if (tx >= min_x) clip_put(term_, reply.y, tx, tw, tok, kTheme.text_secondary, bg, false);
  }
  const Rgb ask_fg = syn_color(Syn::Type);
  const Rgb reply_fg = kTheme.text_primary;

  const int inner_w = reply.w - 2;
  const int reply_h = reply.h - 2;
  int reply_y = reply.y + 1;
  int text_w = 1, tool_w = 1;
  agent_layout(reply.w, &text_w, &tool_w);
  const int text_x0 = reply.x + 2 + agent_icon_w() + 1;

  auto lines = vis_agent(agent_.turns(), text_w, tool_w);
  int vis_h = reply_h;
  if (vis_h < 1) vis_h = 1;
  int max_top = static_cast<int>(lines.size()) - vis_h;
  if (max_top < 0) max_top = 0;
  if (agent_follow_) agent_.set_scroll(max_top);
  int top = agent_.scroll();
  if (top < 0) top = 0;
  if (top > max_top) top = max_top;
  agent_.set_scroll(top);

  int a = agent_sel_a_, bb = agent_sel_b_;
  if (a > bb) std::swap(a, bb);
  for (int i = 0; i < vis_h; ++i) {
    int li = top + i;
    int y = reply_y + i;
    bool hi = a >= 0 && li >= a && li <= bb;
    Rgb row_bg = hi ? kTheme.bg_sel : bg;
    if (hi) term_.fill_row(y, reply.x + 1, inner_w, row_bg);
    if (li < 0 || li >= static_cast<int>(lines.size())) continue;
    const AgentVis& v = lines[static_cast<size_t>(li)];
    int text_x = text_x0;
    if (v.tool) {
      Rgb tfg = v.ok ? kTheme.text_secondary : kTheme.error;
      int tx0 = reply.x + 2;
      clip_put(term_, y, tx0, tool_w, v.s, tfg, row_bg, false);
      continue;
    }
    if (!v.user) {
      int ix = reply.x + 2;
      int iw = agent_icon_w();
      if (v.lead) clip_put(term_, y, ix, iw, kReplyIcon, reply_fg, row_bg, false);
    }
    if (v.chip) {
      draw_sel_chip(term_, y, text_x, text_w, v.s, ask_fg, row_bg);
    } else if (v.user) {
      clip_put(term_, y, text_x, text_w, v.s, ask_fg, row_bg, false);
    } else if (!v.tok.empty()) {
      clip_put_syn(term_, y, text_x, text_w, v.s, v.tok, reply_fg, row_bg);
    } else {
      clip_put(term_, y, text_x, text_w, v.s, reply_fg, row_bg, false);
    }
  }

  std::string q = std::string(kCmdPrefix) + agent_.draft();
  if (!waiting && !agent_.error().empty() && agent_.draft().empty())
    q = std::string(kCmdPrefix) + agent_.error();
  clip_put(term_, prompt.y + 1, prompt.x + 1, prompt.w - 2, q, ask_fg, bg, false);
}

void Editor::open_agent() {
  space_pending_ = false;
  agent_sel_a_ = agent_sel_b_ = -1;
  agent_prompt_ = true;
  agent_follow_ = true;
  agent_hint_.clear();
  agent_.set_draft_col(agent_.draft().size());
  mode_ = Mode::Agent;
}

void Editor::agent_scroll(int n) {
  agent_follow_ = false;
  agent_.scroll_by(n, 8);
}

void Editor::agent_draft_left() {
  std::string& d = agent_.draft();
  size_t c = agent_.draft_col();
  if (c > d.size()) c = d.size();
  if (c == 0) return;
  agent_.set_draft_col(utf8_prev(d, c));
}

void Editor::agent_draft_right() {
  std::string& d = agent_.draft();
  size_t c = agent_.draft_col();
  if (c >= d.size()) {
    agent_.set_draft_col(d.size());
    return;
  }
  agent_.set_draft_col(utf8_next(d, c));
}

std::string Editor::workspace() const {
  char cwd[4096];
  return getcwd(cwd, sizeof(cwd)) ? std::string(cwd) : std::string(".");
}

std::string Editor::buf_path() const { return buf_.path(); }

std::string Editor::project_rules() const {
  const char* names[] = {"AGENTS.md", "Agents.md", "CLAUDE.md", nullptr};
  std::string root = workspace();
  for (int i = 0; names[i]; ++i) {
    std::string p = root + "/" + names[i];
    std::ifstream in(p);
    if (!in) continue;
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string t = ss.str();
    if (t.size() > 3000) t.resize(3000);
    return t;
  }
  return {};
}

std::string Editor::buf_text() const {
  std::string o;
  for (size_t i = 0; i < buf_.nlines(); ++i) {
    if (i) o += '\n';
    o += buf_.line(i);
  }
  return o;
}

bool Editor::set_buf_text(const std::string& text, std::string* err) {
  (void)err;
  snapshot();
  std::vector<std::string> lines;
  size_t i = 0;
  if (text.empty()) {
    lines.emplace_back();
  } else {
    while (i <= text.size()) {
      size_t nl = text.find('\n', i);
      if (nl == std::string::npos) {
        std::string ln = text.substr(i);
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        lines.push_back(std::move(ln));
        break;
      }
      std::string ln = text.substr(i, nl - i);
      if (!ln.empty() && ln.back() == '\r') ln.pop_back();
      lines.push_back(std::move(ln));
      i = nl + 1;
      if (i == text.size()) {
        lines.emplace_back();
        break;
      }
    }
  }
  buf_.replace_all(std::move(lines), true);
  clamp_cursor();
  wrap_w_ = -1;
  return true;
}

void Editor::file_written(const std::string& path) {
  if (buf_.path().empty()) return;
  std::string bp = buf_.path();
  if (bp[0] != '/') {
    char cwd[4096];
    if (getcwd(cwd, sizeof(cwd))) bp = std::string(cwd) + "/" + buf_.path();
  }
  if (path != bp) return;
  snapshot();
  buf_.load(buf_.path());
  clamp_cursor();
  wrap_w_ = -1;
}

void Editor::send_agent() {
  if (agent_.busy()) return;
  std::string q = agent_.draft();
  if (q.empty()) return;
  agent_.draft().clear();
  agent_hint_.clear();
  agent_follow_ = true;
  agent_prompt_ = true;
  std::string ctx;
  if (!buf_.path().empty()) ctx += "file: " + buf_.path() + "\n";
  int from = static_cast<int>(row_) > 40 ? static_cast<int>(row_) - 40 : 0;
  int to = static_cast<int>(row_) + 40;
  if (to > static_cast<int>(buf_.nlines())) to = static_cast<int>(buf_.nlines());
  for (int i = from; i < to; ++i) {
    ctx += buf_.line(static_cast<size_t>(i));
    ctx += '\n';
    if (ctx.size() > 1500) break;
  }
  agent_.send(q, ctx, this);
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
    agent_follow_ = false;
    agent_.scroll_by(-1, reply_h);
    return true;
  }
  if (m.button == 65) {
    agent_follow_ = false;
    agent_.scroll_by(1, reply_h);
    return true;
  }
  if (m.press && !m.motion && m.button == 0) {
    bool in_prompt = m.y >= prompt.y && m.y < prompt.y + prompt.h && m.x >= prompt.x &&
                     m.x < prompt.x + prompt.w;
    if (in_prompt) {
      agent_prompt_ = true;
      return true;
    }
    if (in) agent_prompt_ = false;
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
    int text_w = 1, tool_w = 1;
    agent_layout(reply.w, &text_w, &tool_w);
    auto lines = vis_agent(agent_.turns(), text_w, tool_w);
    for (int i = a; i <= bb; ++i) {
      if (i < 0 || i >= static_cast<int>(lines.size())) continue;
      copied += lines[static_cast<size_t>(i)].s;
      copied += lines[static_cast<size_t>(i)].detail;
      copied += '\n';
    }
    if (!copied.empty()) term_.copy_clipboard(copied);
  }
  return true;
}

bool Editor::handle_agent(int k) {
  if (k == Term::kKeyMouse) return handle_agent_mouse();
  if (k == Term::kKeyEsc) {
    mode_ = Mode::Normal;
    agent_hint_.clear();
    sync_splash();
    return true;
  }
  if (k == Term::kKeyCtrlC) {
    if (!agent_.draft().empty()) {
      agent_.draft().clear();
      agent_.set_draft_col(0);
      return true;
    }
    if (agent_.busy()) {
      agent_.abort();
      agent_queue_.clear();
      agent_hint_ = "cancelled";
    }
    return true;
  }
  if (k == Term::kKeyTab) {
    agent_prompt_ = !agent_prompt_;
    return true;
  }
  if (k == Term::kKeyPgUp || (!agent_prompt_ && (k == Term::kKeyUp || k == 'k'))) {
    agent_scroll(-8);
    return true;
  }
  if (k == Term::kKeyPgDn || (!agent_prompt_ && (k == Term::kKeyDown || k == 'j'))) {
    agent_scroll(8);
    return true;
  }
  if (!agent_prompt_ && k == 'G') {
    agent_follow_ = true;
    agent_.set_scroll(100000);
    return true;
  }
  if (!agent_prompt_ && k == 'g') {
    agent_follow_ = false;
    agent_.set_scroll(0);
    return true;
  }
  if (k == Term::kKeyLeft) {
    if (agent_prompt_) agent_draft_left();
    return true;
  }
  if (k == Term::kKeyRight) {
    if (agent_prompt_) agent_draft_right();
    return true;
  }
  if (k == Term::kKeyHome) {
    if (agent_prompt_) agent_.set_draft_col(0);
    return true;
  }
  if (k == Term::kKeyEnd) {
    if (agent_prompt_) agent_.set_draft_col(agent_.draft().size());
    return true;
  }
  if (k == Term::kKeyCtrlV || k == Term::kKeyPaste) {
    if (!agent_prompt_) return true;
    std::string p = k == Term::kKeyPaste ? term_.last_paste() : term_.paste_clipboard();
    std::string& d = agent_.draft();
    size_t c = agent_.draft_col();
    if (c > d.size()) c = d.size();
    d.insert(c, p);
    agent_.set_draft_col(c + p.size());
    return true;
  }
  if (k == Term::kKeyEnter) {
    if (!agent_prompt_) {
      agent_prompt_ = true;
      return true;
    }
    if (agent_.busy()) {
      if (!agent_.draft().empty()) {
        agent_queue_ = agent_.draft();
        agent_.draft().clear();
        agent_.set_draft_col(0);
      }
      return true;
    }
    send_agent();
    return true;
  }
  if (!agent_prompt_) return true;
  if (k == Term::kKeyBackspace) {
    std::string& d = agent_.draft();
    size_t c = agent_.draft_col();
    if (c > d.size()) c = d.size();
    if (c == 0) return true;
    size_t p = utf8_prev(d, c);
    d.erase(p, c - p);
    agent_.set_draft_col(p);
    return true;
  }
  if (k == Term::kKeyDel) {
    std::string& d = agent_.draft();
    size_t c = agent_.draft_col();
    if (c >= d.size()) return true;
    size_t n = utf8_next(d, c);
    d.erase(c, n - c);
    return true;
  }
  if (k == Term::kKeyCtrlU) {
    agent_.draft().clear();
    agent_.set_draft_col(0);
    return true;
  }
  if (k >= 32 && k < 0x1000) {
    char enc[4];
    size_t n = utf8_encode(static_cast<char32_t>(k), enc);
    std::string& d = agent_.draft();
    size_t c = agent_.draft_col();
    if (c > d.size()) c = d.size();
    d.insert(c, enc, n);
    agent_.set_draft_col(c + n);
    agent_hint_.clear();
  }
  return true;
}

void Editor::copy_shell_sel() {
  if (shell_sel_ay_ < 0) return;
  int y0 = shell_sel_ay_, x0 = shell_sel_ax_, y1 = shell_sel_by_, x1 = shell_sel_bx_;
  shell_sel_norm(&y0, &x0, &y1, &x1);
  const int cols = shell_.cols();
  const int rows = shell_.rows();
  if (y0 < 0) y0 = 0;
  if (y1 >= rows) y1 = rows - 1;
  std::string copied;
  for (int y = y0; y <= y1; ++y) {
    int xa = (y == y0) ? x0 : 0;
    int xb = (y == y1) ? x1 : cols - 1;
    if (xa < 0) xa = 0;
    if (xb >= cols) xb = cols - 1;
    std::string line;
    for (int x = xa; x <= xb; ++x) {
      char32_t ch = shell_.at(y, x).ch;
      if (!ch) continue;
      char enc[4];
      size_t n = utf8_encode(ch, enc);
      line.append(enc, n);
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    if (y > y0) copied += '\n';
    copied += line;
  }
  if (!copied.empty()) term_.copy_clipboard(copied);
}

bool Editor::handle_shell_mouse() {
  Term::Mouse m;
  if (!term_.last_mouse(&m)) return true;
  Box b;
  int tx, ty, inner_w, inner_h;
  shell_inner(term_.rows(), term_.cols(), &b, &tx, &ty, &inner_w, &inner_h);
  auto clamp_cell = [&](int* sy, int* sx) {
    if (*sy < 0) *sy = 0;
    if (*sy >= inner_h) *sy = inner_h > 0 ? inner_h - 1 : 0;
    if (*sx < 0) *sx = 0;
    if (*sx >= inner_w) *sx = inner_w > 0 ? inner_w - 1 : 0;
  };
  if (m.button == 64) {
    shell_.scroll_by(1);
    shell_sel_ay_ = -1;
    shell_drag_ = false;
    return true;
  }
  if (m.button == 65) {
    shell_.scroll_by(-1);
    shell_sel_ay_ = -1;
    shell_drag_ = false;
    return true;
  }
  if (m.button != 0 && m.button != 3) return true;
  bool in_inner = m.x >= tx && m.x < tx + inner_w && m.y >= ty && m.y < ty + inner_h;
  if (!in_inner && !shell_drag_) {
    if (m.press && !m.motion) shell_sel_ay_ = -1;
    return true;
  }
  int sy = m.y - ty;
  int sx = m.x - tx;
  clamp_cell(&sy, &sx);
  if (m.press && !m.motion) {
    shell_sel_ay_ = shell_sel_by_ = sy;
    shell_sel_ax_ = shell_sel_bx_ = sx;
    shell_drag_ = true;
    return true;
  }
  if ((m.motion || m.press) && shell_drag_) {
    shell_sel_by_ = sy;
    shell_sel_bx_ = sx;
    return true;
  }
  if (!m.press && shell_drag_) {
    shell_drag_ = false;
    shell_sel_by_ = sy;
    shell_sel_bx_ = sx;
    copy_shell_sel();
  }
  return true;
}

bool Editor::handle_shell(int k) {
  if (!shell_.alive()) {
    close_shell();
    return true;
  }
  if (k == Term::kKeyMouse) return handle_shell_mouse();
  if (k == Term::kKeyCtrlC && shell_sel_ay_ >= 0) {
    copy_shell_sel();
    return true;
  }
  if (k == Term::kKeyCtrlV || k == Term::kKeyPaste) {
    const std::string s = k == Term::kKeyPaste ? term_.last_paste() : term_.paste_clipboard();
    if (!s.empty()) shell_.write_bytes(s.data(), s.size());
    pump_shell();
    return true;
  }
  if (k == Term::kKeyPgUp || k == Term::kKeyPgDn) {
    shell_sel_ay_ = -1;
    shell_drag_ = false;
  } else if (k != Term::kKeyEsc) {
    shell_sel_ay_ = -1;
    shell_drag_ = false;
  }
  shell_.write_key(k);
  pump_shell();
  return true;
}

void Editor::place_cursor() {
  int vis = 0, xoff = 0;
  vis_at(row_, col_, &vis, &xoff);
  int y = text_top() + vis - top_;
  int x = text_x0() + xoff;
  if (mode_ == Mode::Shell) {
    Box b;
    int tx, ty, iw, ih;
    shell_inner(term_.rows(), term_.cols(), &b, &tx, &ty, &iw, &ih);
    if (shell_.scroll() == 0) {
      y = ty + shell_.cy();
      x = tx + shell_.cx();
    } else {
      y = ty + ih - 1;
      x = tx;
    }
  } else if (mode_ == Mode::Agent) {
    Box reply, prompt;
    agent_boxes(term_.rows(), term_.cols(), &reply, &prompt);
    if (!agent_prompt_) {
      term_.hide_cursor();
      return;
    }
    y = prompt.y + 1;
    const std::string& d = agent_.draft();
    size_t col = agent_.draft_col();
    if (col > d.size()) col = d.size();
    int dw = display_width(kCmdPrefix, sizeof(kCmdPrefix) - 1) + display_width(d, col);
    int inner = prompt.w - 2;
    if (dw >= inner) dw = inner > 0 ? inner - 1 : 0;
    x = prompt.x + 1 + dw;
  } else if (mode_ == Mode::Find) {
    if (finder_.mode() == Finder::Mode::Tags || finder_.mode() == Finder::Mode::Bufs ||
      finder_.mode() == Finder::Mode::Outline || finder_.mode() == Finder::Mode::Complete) {
      Box list, content;
      find_pair_boxes(term_.rows(), term_.cols(), &list, &content,
                     finder_.mode() == Finder::Mode::Buffer);
      y = list.y + 1 + static_cast<int>(find_sel_) - find_top_;
      x = list.x + 1 + 2;
    } else {
      Box b = find_query_box(term_.rows(), term_.cols());
      int inner = b.w - 2;
      int dw = display_width(kCmdPrefix, sizeof(kCmdPrefix) - 1) +
               display_width(finder_.query(), finder_.query().size());
      int cx = dw;
      if (cx >= inner) cx = inner > 0 ? inner - 1 : 0;
      y = b.y + 1;
      x = b.x + 1 + cx;
    }
  } else if (mode_ == Mode::Tree || mode_ == Mode::TreeInput || mode_ == Mode::Help) {
    term_.hide_cursor();
    return;
  } else if (mode_ == Mode::Diff) {
    Box list, commits, left, right;
    diff_boxes(term_.rows(), term_.cols(), &list, &commits, &left, &right);
    y = left.y + 1;
    x = left.x + 1;
  } else if (mode_ == Mode::Command || mode_ == Mode::Search) {
    if (save_ask_pending_) {
      term_.hide_cursor();
      return;
    }
    Box b = command_box(term_.rows(), term_.cols());
    int inner = b.w - 2;
    std::string shown;
    if (name_pending_) {
      shown = " Plz name the file (enter) > " + cmd_;
    } else if (mode_ == Mode::Search) {
      shown = std::string(kCmdPrefix) + cmd_;
    } else {
      shown = std::string(kCmdPrefix) + cmd_;
    }
    int dw = display_width(shown, shown.size());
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
  find_click_idx_ = static_cast<size_t>(-1);
  find_preview_off_ = 0;
  find_preview_sel_ = static_cast<size_t>(-1);
  mode_ = Mode::Find;
}

void Editor::open_find_buffer() {
  space_pending_ = false;
  finder_.open_buffer(buf_.path(), buf_.lines());
  find_sel_ = 0;
  find_top_ = 0;
  find_click_idx_ = static_cast<size_t>(-1);
  find_preview_off_ = 0;
  find_preview_sel_ = static_cast<size_t>(-1);
  mode_ = Mode::Find;
}

void Editor::center_on_row() {
  int inner_h = text_inner_h();
  if (inner_h < 1) inner_h = 1;
  int vis = 0, xoff = 0;
  vis_at(row_, col_, &vis, &xoff);
  top_ = vis - inner_h / 2;
  if (top_ < 0) top_ = 0;
}

void Editor::set_jump_hl(size_t row, size_t col, size_t len) {
  hl_row_ = row;
  hl_col_ = col;
  hl_len_ = len;
}

bool Editor::word_bound_ok(const std::string& ln, size_t at) const {
  if (!search_word_) return true;
  if (at > 0) {
    unsigned char p = static_cast<unsigned char>(ln[at - 1]);
    if (std::isalnum(p) || p == '_' || p == '$') return false;
  }
  size_t e = at + search_.size();
  if (e < ln.size()) {
    unsigned char n = static_cast<unsigned char>(ln[e]);
    if (std::isalnum(n) || n == '_' || n == '$') return false;
  }
  return true;
}

void Editor::collect_search_hits(size_t /*row*/, const std::string& ln, std::vector<size_t>* hits) const {
  hits->clear();
  if (search_.empty() || ln.size() < search_.size()) return;
  size_t at = 0;
  while (at < ln.size()) {
    at = ln.find(search_, at);
    if (at == std::string::npos) break;
    if (word_bound_ok(ln, at)) hits->push_back(at);
    ++at;
  }
}

bool Editor::search_from(size_t row, size_t col, bool fwd, bool wrap) {
  if (search_.empty() || buf_.nlines() == 0) return false;
  auto hit = [&](size_t r, size_t at) {
    row_ = r;
    col_ = at;
    set_jump_hl(r, at, search_.size());
    center_on_row();
    set_curswant();
    return true;
  };
  const size_t n = buf_.nlines();
  if (fwd) {
    for (size_t r = row; r < n; ++r) {
      const std::string& ln = buf_.line(r);
      size_t from = r == row ? col : 0;
      size_t at = from;
      while (at < ln.size()) {
        at = ln.find(search_, at);
        if (at == std::string::npos) break;
        if (word_bound_ok(ln, at)) return hit(r, at);
        ++at;
      }
    }
    if (!wrap) return false;
    for (size_t r = 0; r <= row && r < n; ++r) {
      const std::string& ln = buf_.line(r);
      size_t at = 0;
      while (at < ln.size()) {
        at = ln.find(search_, at);
        if (at == std::string::npos) break;
        if (word_bound_ok(ln, at) && (r < row || at < col)) return hit(r, at);
        ++at;
      }
    }
    return false;
  }
  for (size_t r = row + 1; r > 0; --r) {
    size_t ri = r - 1;
    const std::string& ln = buf_.line(ri);
    size_t last = ri == row ? col : ln.size();
    if (last < search_.size()) continue;
    size_t at = last - search_.size();
    for (;;) {
      size_t found = ln.rfind(search_, at);
      if (found == std::string::npos) break;
      if (found + search_.size() <= last && word_bound_ok(ln, found)) return hit(ri, found);
      if (found == 0) break;
      at = found - 1;
    }
  }
  if (!wrap) return false;
  for (size_t r = n; r > row; --r) {
    size_t ri = r - 1;
    const std::string& ln = buf_.line(ri);
    if (ln.size() < search_.size()) continue;
    size_t at = ln.size() - search_.size();
    for (;;) {
      size_t found = ln.rfind(search_, at);
      if (found == std::string::npos) break;
      if (word_bound_ok(ln, found)) return hit(ri, found);
      if (found == 0) break;
      at = found - 1;
    }
  }
  return false;
}

bool Editor::search_word(bool fwd) {
  std::string w = ident_at_cursor();
  if (w.empty()) {
    msg_ = "no identifier";
    return true;
  }
  search_ = std::move(w);
  search_word_ = true;
  search_fwd_ = fwd;
  size_t r = row_, c = col_;
  const std::string& ln = buf_.line(r);
  size_t a = c;
  if (a > ln.size()) a = ln.size();
  auto is_id = [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == '$'; };
  if (a == ln.size() || !is_id(static_cast<unsigned char>(ln[a]))) {
    if (a == 0) {
      msg_ = search_;
      return true;
    }
    --a;
  }
  while (a > 0 && is_id(static_cast<unsigned char>(ln[a - 1]))) --a;
  row_ = r;
  col_ = a;
  set_jump_hl(r, a, search_.size());
  set_curswant();
  show_search_count();
  return true;
}

void Editor::show_search_count() {
  if (search_.empty()) return;
  int total = 0, idx = 0;
  for (size_t i = 0; i < buf_.nlines(); ++i) {
    std::vector<size_t> hits;
    collect_search_hits(i, buf_.line(i), &hits);
    for (size_t at : hits) {
      ++total;
      if (i < row_ || (i == row_ && at <= col_)) idx = total;
    }
  }
  if (total == 0) {
    msg_ = search_;
    return;
  }
  char buf[80];
  std::snprintf(buf, sizeof(buf), "%s  %d/%d", search_.c_str(), idx, total);
  msg_ = buf;
}

bool Editor::search_next(bool fwd) {
  if (search_.empty()) {
    msg_ = "no search";
    return true;
  }
  size_t r = row_;
  size_t c = col_;
  if (fwd) {
    if (c < buf_.line(r).size()) c = utf8_next(buf_.line(r), c);
    else if (r + 1 < buf_.nlines()) {
      ++r;
      c = 0;
    }
  } else if (c > 0) {
    c = utf8_prev(buf_.line(r), c);
  } else if (r > 0) {
    --r;
    c = buf_.line(r).size();
  }
  if (!search_from(r, c, fwd, true)) {
    msg_ = "no match";
    return true;
  }
  show_search_count();
  return true;
}

bool Editor::open_find_hit() {
  if (finder_.empty() || find_sel_ >= finder_.size()) return true;
  if (finder_.mode() == Finder::Mode::Bufs) {
    if (!switch_buf(find_sel_)) msg_ = "cannot open";
    mode_ = Mode::Normal;
    sync_splash();
    return true;
  }
  if (finder_.mode() == Finder::Mode::Complete) {
    apply_complete(find_sel_);
    mode_ = Mode::Insert;
    return true;
  }
  const FindHit& h = finder_.hit(find_sel_);
  bool tags = finder_.mode() == Finder::Mode::Tags;
  bool same = !buf_.path().empty() && buf_.path() == h.path;
  if (!same && buf_.dirty()) {
    msg_ = "no write since last change";
    mode_ = Mode::Normal;
    sync_splash();
    return true;
  }
  if (tags) jumps_.push_back({buf_.path(), row_, col_});
  if (!same) {
    if (!open(h.path)) {
      if (tags && !jumps_.empty()) jumps_.pop_back();
      msg_ = "cannot open";
      mode_ = Mode::Normal;
      sync_splash();
      return true;
    }
    top_ = left_ = 0;
  }
  if (h.line > 0) {
    row_ = static_cast<size_t>(h.line - 1);
    col_ = static_cast<size_t>(h.col);
    size_t len = h.len > 0 ? static_cast<size_t>(h.len) : buf_.line(row_).size();
    set_jump_hl(row_, col_, len);
    center_on_row();
  } else {
    row_ = col_ = 0;
    hl_len_ = 0;
  }
  set_curswant();
  mode_ = Mode::Normal;
  sync_splash();
  return true;
}

bool Editor::handle_find_mouse() {
  Term::Mouse m;
  if (!term_.last_mouse(&m)) return true;
  Box list, content;
  find_pair_boxes(term_.rows(), term_.cols(), &list, &content,
                  finder_.mode() == Finder::Mode::Buffer);
  if (finder_.mode() == Finder::Mode::Tags || finder_.mode() == Finder::Mode::Bufs ||
      finder_.mode() == Finder::Mode::Outline || finder_.mode() == Finder::Mode::Complete) {
    int bottom = term_.rows() - kPadV - kFooter;
    list.h = bottom - list.y;
  }
  auto in_inner = [&](const Box& b) {
    return m.x > b.x && m.x < b.x + b.w - 1 && m.y > b.y && m.y < b.y + b.h - 1;
  };
  bool in_list = in_inner(list);
  bool in_preview = in_inner(content);
  if (m.button == 64 || m.button == 65) {
    if (in_preview) {
      if (finder_.empty() || find_sel_ >= finder_.size()) return true;
      const FindHit& h = finder_.hit(find_sel_);
      int inner_h = content.h - 2;
      if (inner_h < 1) inner_h = 1;
      if (find_preview_sel_ != find_sel_) {
        find_preview_off_ = 0;
        find_preview_sel_ = find_sel_;
      }
      int base = h.line > 0 ? std::max(1, h.line - inner_h / 2) : 1;
      if (m.button == 64) {
        if (base + find_preview_off_ > 1) --find_preview_off_;
      } else {
        int start = base + find_preview_off_;
        if (start < 1) start = 1;
        auto lines = file_slice(h.path, start + inner_h / 2, inner_h);
        if (static_cast<int>(lines.size()) >= inner_h) ++find_preview_off_;
      }
      return true;
    }
    if (!in_list) return true;
    if (m.button == 64) {
      if (find_sel_ > 0) --find_sel_;
    } else if (!finder_.empty() && find_sel_ + 1 < finder_.size()) {
      ++find_sel_;
    }
    return true;
  }
  if (!in_list) return true;
  if (m.button != 0 || !m.press || m.motion) return true;
  int row = m.y - (list.y + 1);
  int inner_h = list.h - 2;
  if (row < 0 || row >= inner_h) return true;
  size_t idx = static_cast<size_t>(find_top_ + row);
  if (idx >= finder_.size()) return true;
  timespec now {};
  clock_gettime(CLOCK_MONOTONIC, &now);
  bool dbl = idx == find_click_idx_;
  if (dbl) {
    long ms = (now.tv_sec - find_click_ts_.tv_sec) * 1000L +
              (now.tv_nsec - find_click_ts_.tv_nsec) / 1000000L;
    dbl = ms >= 0 && ms < 400;
  }
  find_sel_ = idx;
  find_click_idx_ = idx;
  find_click_ts_ = now;
  if (dbl) return open_find_hit();
  return true;
}

bool Editor::handle_find(int k) {
  if (k == Term::kKeyMouse) return handle_find_mouse();
  if (k == Term::kKeyEsc) {
    mode_ = Mode::Normal;
    sync_splash();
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
  if (finder_.mode() == Finder::Mode::Tags || finder_.mode() == Finder::Mode::Bufs ||
      finder_.mode() == Finder::Mode::Outline || finder_.mode() == Finder::Mode::Complete)
    return true;
  if (k == Term::kKeyBackspace) {
    std::string q = finder_.query();
    if (!q.empty()) {
      q.resize(utf8_prev(q, q.size()));
      finder_.set_query(q);
      find_sel_ = 0;
      find_top_ = 0;
      find_preview_off_ = 0;
      find_preview_sel_ = static_cast<size_t>(-1);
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
    find_preview_off_ = 0;
    find_preview_sel_ = static_cast<size_t>(-1);
    return true;
  }
  return true;
}



void Editor::open_tree() {
  tree_.open_cwd();
  tree_sel_ = 0;
  tree_top_ = 0;
  tree_left_ = 0;
  if (!buf_.path().empty()) {
    int idx = tree_.reveal(buf_.path());
    if (idx >= 0) tree_sel_ = static_cast<size_t>(idx);
  }
  tree_yank_pending_ = false;
  tree_del_pending_ = false;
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
  clock_gettime(CLOCK_MONOTONIC, &yank_toast_ts_);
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
      if (idx < tree_.size()) {
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        bool dbl = idx == tree_click_idx_;
        if (dbl) {
          long ms = (now.tv_sec - tree_click_ts_.tv_sec) * 1000L +
                    (now.tv_nsec - tree_click_ts_.tv_nsec) / 1000000L;
          dbl = ms >= 0 && ms < 400;
        }
        tree_sel_ = idx;
        tree_click_idx_ = idx;
        tree_click_ts_ = now;
        if (dbl) {
          tree_drag_ = false;
          return open_tree_entry();
        }
      }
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

bool Editor::open_tree_file(const std::string& path, bool split, bool hex) {
  if (is_compressed(path) && !hex) {
    msg_ = "compressed, not opened";
    return true;
  }
  if (!split && buf_.dirty() && buf_.path() != path) {
    msg_ = "no write since last change";
    return true;
  }
  if (split) {
    if (!split_) {
      other_.buf = buf_;
      other_.row = row_;
      other_.col = col_;
      other_.top = top_;
      other_.curswant = curswant_;
      other_live_ = true;
      split_ = true;
      pane_ = 1;
    }
  }
  if (hex) {
    stash_buf();
    if (!buf_.load(path, true)) {
      msg_ = "cannot open";
      return true;
    }
    row_ = col_ = 0;
    curswant_ = 0;
    top_ = left_ = 0;
    wrap_w_ = -1;
    splash_ = false;
    mode_ = Mode::Normal;
    return true;
  }
  if (!open(path)) {
    msg_ = "cannot open";
    return true;
  }
  row_ = col_ = 0;
  curswant_ = 0;
  top_ = left_ = 0;
  mode_ = Mode::Normal;
  sync_splash();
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
  return open_tree_file(n->path, false);
}

bool Editor::handle_tree(int k) {
  if (k == Term::kKeyMouse) return handle_tree_mouse();
  msg_.clear();
  if (k == Term::kKeyEsc) {
    tree_yank_pending_ = false;
    tree_del_pending_ = false;
    yank_toast_.clear();
    mode_ = Mode::Normal;
    sync_splash();
    return true;
  }
  if (tree_del_pending_) {
    tree_del_pending_ = false;
    yank_toast_.clear();
    if (k == 'y' || k == 'Y') return do_tree_delete();
    msg_ = "delete aborted";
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
  if (k == 'd') return confirm_tree_delete();
  if (k == 'q') {
    mode_ = Mode::Normal;
    sync_splash();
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
  if (k == Term::kKeyLeft) {
    if (tree_left_ > 0) {
      --tree_left_;
      return true;
    }
    if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
    const TreeNode* n = tree_.row(tree_sel_).node;
    if (n->is_dir && n->expanded) tree_.toggle(tree_sel_);
    return true;
  }
  if (k == 'h') {
    if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
    const TreeNode* n = tree_.row(tree_sel_).node;
    if (n->is_dir) {
      if (n->expanded) tree_.toggle(tree_sel_);
      return true;
    }
    return open_tree_file(n->path, false, true);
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
  if (k == 'x') {
    if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
    int idx = tree_.collapse(tree_sel_);
    if (idx >= 0) tree_sel_ = static_cast<size_t>(idx);
    if (tree_sel_ >= tree_.size() && !tree_.empty()) tree_sel_ = tree_.size() - 1;
    return true;
  }
  if (k == 'a') {
    begin_tree_input(false);
    return true;
  }
  if (k == 'm') {
    begin_tree_input(true);
    return true;
  }
  if (k == 's') {
    if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
    const TreeNode* n = tree_.row(tree_sel_).node;
    if (n->is_dir) {
      tree_.toggle(tree_sel_);
      return true;
    }
    return open_tree_file(n->path, true);
  }
  if (k == 't') {
    if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
    const TreeNode* n = tree_.row(tree_sel_).node;
    if (n->is_dir) {
      tree_.toggle(tree_sel_);
      return true;
    }
    return open_tree_file(n->path, false);
  }
  return true;
}

void Editor::begin_tree_input(bool rename) {
  if (tree_.empty() || tree_sel_ >= tree_.size()) return;
  tree_rename_ = rename;
  tree_input_.clear();
  if (rename) {
    tree_input_ = tree_.row(tree_sel_).node->name;
  } else {
    // nvim-style: type the new name on this row
    tree_input_.clear();
  }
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

bool Editor::confirm_tree_delete() {
  if (tree_.empty() || tree_sel_ >= tree_.size()) {
    msg_ = "nothing to delete";
    return true;
  }
  const TreeNode* n = tree_.row(tree_sel_).node;
  if (n->path == tree_.root()) {
    msg_ = "cannot delete root";
    return true;
  }
  tree_del_pending_ = true;
  yank_toast_ = n->is_dir ? (n->name + "/ [y/n]") : (n->name + " [y/n]");
  clock_gettime(CLOCK_MONOTONIC, &yank_toast_ts_);
  msg_ = n->is_dir ? "delete dir? y/n" : "delete? y/n";
  return true;
}

bool Editor::do_tree_delete() {
  if (tree_.empty() || tree_sel_ >= tree_.size()) return true;
  const TreeNode* n = tree_.row(tree_sel_).node;
  std::string path = n->path;
  auto slash = path.find_last_of('/');
  std::string parent = slash == std::string::npos ? tree_.root() : path.substr(0, slash);
  if (parent.empty()) parent = "/";
  if (!rm_tree(path)) {
    msg_ = "delete failed";
    return true;
  }
  auto under = [&](const std::string& p) {
    if (p.empty()) return false;
    if (p == path) return true;
    return p.size() > path.size() && p.compare(0, path.size(), path) == 0 && p[path.size()] == '/';
  };
  if (split_ && other_live_ && under(other_.buf.path())) {
    split_ = false;
    other_live_ = false;
    pane_ = 0;
  }
  for (size_t i = 0; i < bufs_.size();) {
    if (under(bufs_[i].buf.path()))
      bufs_.erase(bufs_.begin() + static_cast<std::ptrdiff_t>(i));
    else
      ++i;
  }
  if (under(buf_.path())) close_buf(true);
  tree_.reload_dir(parent);
  int idx = tree_.index_of(parent);
  if (idx >= 0) tree_sel_ = static_cast<size_t>(idx);
  if (tree_sel_ >= tree_.size() && !tree_.empty()) tree_sel_ = tree_.size() - 1;
  msg_ = "deleted";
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

void Editor::sel_bounds(size_t* ar, size_t* ac, size_t* br, size_t* bc) const {
  *ar = sel_row_;
  *ac = sel_col_;
  *br = row_;
  *bc = col_;
  if (*ar > *br || (*ar == *br && *ac > *bc)) {
    std::swap(*ar, *br);
    std::swap(*ac, *bc);
  }
  if (sel_line_) {
    *ac = 0;
    *bc = buf_.line(*br).size();
  }
}

std::string Editor::sel_text() const {
  if (!sel_on_) return {};
  size_t ar, ac, br, bc;
  sel_bounds(&ar, &ac, &br, &bc);
  std::string out;
  if (ar == br) {
    const std::string& ln = buf_.line(ar);
    if (ac > ln.size()) ac = ln.size();
    if (bc > ln.size()) bc = ln.size();
    out = ln.substr(ac, bc - ac);
    if (sel_line_) out += '\n';
    return out;
  }
  {
    const std::string& ln = buf_.line(ar);
    size_t a = ac > ln.size() ? ln.size() : ac;
    out = ln.substr(a);
    out += '\n';
  }
  for (size_t r = ar + 1; r < br; ++r) {
    out += buf_.line(r);
    out += '\n';
  }
  {
    const std::string& ln = buf_.line(br);
    size_t b = bc > ln.size() ? ln.size() : bc;
    out += ln.substr(0, b);
    if (sel_line_) out += '\n';
  }
  return out;
}

void Editor::delete_sel() {
  if (!sel_on_) return;
  size_t ar, ac, br, bc;
  sel_bounds(&ar, &ac, &br, &bc);
  if (ar == br) {
    std::string ln = buf_.line(ar);
    if (ac > ln.size()) ac = ln.size();
    if (bc > ln.size()) bc = ln.size();
    ln.erase(ac, bc - ac);
    buf_.set_line(ar, ln);
    if (sel_line_ && buf_.nlines() > 1) {
      if (ar + 1 < buf_.nlines()) buf_.join(ar);
      else if (ar > 0) {
        buf_.join(ar - 1);
        ar -= 1;
        ac = buf_.line(ar).size();
      }
    }
    row_ = ar;
    col_ = ac;
    clear_sel();
    set_curswant();
    return;
  }
  std::string first = buf_.line(ar);
  std::string last = buf_.line(br);
  if (ac > first.size()) ac = first.size();
  if (bc > last.size()) bc = last.size();
  first.resize(ac);
  first += last.substr(bc);
  buf_.set_line(ar, first);
  for (size_t r = br; r > ar; --r) buf_.join(ar);
  if (sel_line_ && ar + 1 < buf_.nlines() && buf_.line(ar).empty()) buf_.join(ar);
  row_ = ar;
  col_ = ac;
  clear_sel();
  set_curswant();
}

void Editor::snapshot() {
  UndoFrame f;
  f.lines = buf_.lines();
  f.dirty = buf_.dirty();
  f.row = row_;
  f.col = col_;
  f.reg = reg_;
  f.reg_line = reg_line_;
  undo_.push_back(std::move(f));
  if (undo_.size() > 64) undo_.erase(undo_.begin());
  redo_.clear();
}

void Editor::remember_change(char kind) {
  last_.kind = kind;
  last_.op = op_pending_;
  last_.inner = inner_pending_;
  last_.sel = sel_on_;
  last_.sel_line = sel_line_;
  last_.count = repeat();
  last_.text.clear();
  last_.linewise = false;
}

bool Editor::repeat_last() {
  if (!last_.kind) {
    msg_ = "no change to repeat";
    return true;
  }
  int n = count_ > 0 ? count_ : last_.count;
  count_ = n;
  char kind = last_.kind;
  if (kind == 'x') {
    snapshot();
    for (int i = 0; i < n; ++i) buf_.erase(row_, col_);
    last_.count = n;
    count_ = 0;
    set_curswant();
    return true;
  }
  if (kind == '~') {
    count_ = n;
    return toggle_case();
  }
  if (kind == 'g') return toggle_comment();
  if (kind == '>' || kind == '<') {
    count_ = n;
    op_pending_ = kind;
    return shift_indent(kind == '<');
  }
  if (kind == 'd' || kind == 'c') {
    bool inner = last_.inner;
    bool line = last_.op == kind;
    std::string t = last_.text;
    count_ = n;
    if (line) return op_line(kind);
    op_pending_ = 0;
    inner_pending_ = false;
    count_ = 0;
    char from = insert_from_;
    insert_from_ = 0;
    for (int i = 0; i < n; ++i) op_word(kind, inner);
    insert_from_ = from;
    if (kind == 'c' && !t.empty()) {
      snapshot();
      buf_.insert_str(row_, col_, t);
      col_ += t.size();
    }
    last_.kind = kind;
    last_.op = 0;
    last_.inner = inner;
    last_.count = n;
    last_.text = std::move(t);
    set_curswant();
    return true;
  }
  if (kind == 'p') {
    std::string s = reg_;
    bool lw = last_.linewise;
    count_ = 0;
    for (int i = 0; i < n; ++i) paste_text(s, lw);
    last_.kind = 'p';
    last_.linewise = lw;
    last_.count = n;
    return true;
  }
  if (kind == 'i') {
    if (last_.text.empty()) return true;
    std::string t = last_.text;
    snapshot();
    for (int i = 0; i < n; ++i) {
      size_t k = 0;
      while (k < t.size()) {
        size_t nl = t.find('\n', k);
        if (nl == std::string::npos) {
          buf_.insert_str(row_, col_, t.substr(k));
          col_ += t.size() - k;
          break;
        }
        buf_.insert_str(row_, col_, t.substr(k, nl - k));
        col_ += nl - k;
        buf_.split(row_, col_);
        row_ += 1;
        col_ = 0;
        k = nl + 1;
      }
    }
    last_.kind = 'i';
    last_.text = std::move(t);
    last_.count = n;
    count_ = 0;
    set_curswant();
    return true;
  }
  count_ = 0;
  return true;
}

bool Editor::undo_last() {
  if (undo_.empty()) {
    msg_ = "already at oldest change";
    return true;
  }
  UndoFrame cur;
  cur.lines = buf_.lines();
  cur.dirty = buf_.dirty();
  cur.row = row_;
  cur.col = col_;
  cur.reg = reg_;
  cur.reg_line = reg_line_;
  UndoFrame f = std::move(undo_.back());
  undo_.pop_back();
  redo_.push_back(std::move(cur));
  buf_.replace_all(std::move(f.lines), f.dirty);
  row_ = f.row;
  col_ = f.col;
  reg_ = std::move(f.reg);
  reg_line_ = f.reg_line;
  if (row_ >= buf_.nlines()) row_ = buf_.nlines() ? buf_.nlines() - 1 : 0;
  if (col_ > buf_.line(row_).size()) col_ = buf_.line(row_).size();
  wrap_w_ = -1;
  git_rev_ = static_cast<uint64_t>(-1);
  clear_sel();
  set_curswant();
  return true;
}

bool Editor::redo_last() {
  if (redo_.empty()) {
    msg_ = "already at newest change";
    return true;
  }
  UndoFrame cur;
  cur.lines = buf_.lines();
  cur.dirty = buf_.dirty();
  cur.row = row_;
  cur.col = col_;
  cur.reg = reg_;
  cur.reg_line = reg_line_;
  UndoFrame f = std::move(redo_.back());
  redo_.pop_back();
  undo_.push_back(std::move(cur));
  buf_.replace_all(std::move(f.lines), f.dirty);
  row_ = f.row;
  col_ = f.col;
  reg_ = std::move(f.reg);
  reg_line_ = f.reg_line;
  if (row_ >= buf_.nlines()) row_ = buf_.nlines() ? buf_.nlines() - 1 : 0;
  if (col_ > buf_.line(row_).size()) col_ = buf_.line(row_).size();
  wrap_w_ = -1;
  git_rev_ = static_cast<uint64_t>(-1);
  clear_sel();
  set_curswant();
  return true;
}

void Editor::refresh_git() {
  if (git_path_ == buf_.path() && git_rev_ == buf_.rev() && git_marks_.size() == buf_.nlines())
    return;
  git_path_ = buf_.path();
  git_rev_ = buf_.rev();
  git_marks_ = diff_.line_marks(buf_.path(), buf_.lines());
}

char Editor::git_mark(size_t row) const {
  const_cast<Editor*>(this)->refresh_git();
  if (row >= git_marks_.size()) return ' ';
  return git_marks_[row];
}

bool Editor::complete() {
  std::string prefix = ident_at_cursor();
  if (prefix.empty()) {
    insert_indent_unit();
    return true;
  }
  size_t a = col_;
  const std::string& ln = buf_.line(row_);
  if (a > ln.size()) a = ln.size();
  while (a > 0) {
    unsigned char c = static_cast<unsigned char>(ln[a - 1]);
    if (!(std::isalnum(c) || c == '_' || c == '$')) break;
    --a;
  }
  std::vector<std::string> cands;
  auto add = [&](const std::string& w) {
    if (w.size() <= prefix.size()) return;
    if (w.compare(0, prefix.size(), prefix) != 0) return;
    for (const auto& x : cands)
      if (x == w) return;
    cands.push_back(w);
  };
  const std::string& ft = buf_.filetype();
  if (ft == "rust") {
    for (const char* const* p = kRsKw; *p; ++p) add(*p);
    for (const char* const* p = kRsTy; *p; ++p) add(*p);
  } else if (ft == "c" || ft == "cpp" || ft == "objc" || ft == "objcpp") {
    for (const char* const* p = kCKw; *p; ++p) add(*p);
    for (const char* const* p = kCTy; *p; ++p) add(*p);
  } else if (ft == "make") {
    for (const char* const* p = kMakeKw; *p; ++p) add(*p);
  } else {
    for (const char* const* p = kCommonKw; *p; ++p) add(*p);
  }
  for (size_t r = 0; r < buf_.nlines(); ++r) {
    const std::string& line = buf_.line(r);
    size_t i = 0;
    while (i < line.size()) {
      unsigned char c = static_cast<unsigned char>(line[i]);
      if (std::isalpha(c) || c == '_' || c == '$') {
        size_t j = i + 1;
        while (j < line.size()) {
          unsigned char d = static_cast<unsigned char>(line[j]);
          if (!(std::isalnum(d) || d == '_' || d == '$')) break;
          ++j;
        }
        add(line.substr(i, j - i));
        i = j;
        continue;
      }
      ++i;
    }
  }
  if (cands.empty()) {
    insert_indent_unit();
    return true;
  }
  std::sort(cands.begin(), cands.end());
  if (cands.size() == 1) {
    apply_complete_pick(cands.front(), a, prefix.size());
    return true;
  }
  complete_cands_ = std::move(cands);
  complete_a_ = a;
  complete_n_ = prefix.size();
  std::vector<FindHit> hits;
  for (const auto& w : complete_cands_) {
    FindHit h;
    h.kind = FindHit::Word;
    h.path = buf_.path();
    h.label = w;
    h.line = static_cast<int>(row_) + 1;
    hits.push_back(std::move(h));
  }
  finder_.open_hits(Finder::Mode::Complete, std::move(hits));
  find_sel_ = 0;
  find_top_ = 0;
  mode_ = Mode::Find;
  return true;
}

void Editor::apply_complete_pick(const std::string& pick, size_t a, size_t n) {
  snapshot();
  std::string line = buf_.line(row_);
  if (a > line.size()) a = line.size();
  size_t b = a + n;
  if (b > line.size()) b = line.size();
  line.replace(a, b - a, pick);
  buf_.set_line(row_, std::move(line));
  col_ = a + pick.size();
  set_curswant();
}

void Editor::apply_complete(size_t i) {
  if (i >= complete_cands_.size()) return;
  apply_complete_pick(complete_cands_[i], complete_a_, complete_n_);
  complete_cands_.clear();
}

void Editor::paste_text(const std::string& s, bool linewise) {
  if (s.empty()) {
    msg_ = "clipboard empty";
    return;
  }
  snapshot();
  if (buf_.nlines() == 0) buf_.new_file(buf_.path());
  if (linewise) {
    size_t dest = row_ + 1;
    if (dest > buf_.nlines()) dest = buf_.nlines();
    size_t i = 0;
    size_t first = dest;
    while (i < s.size()) {
      size_t nl = s.find('\n', i);
      if (nl == std::string::npos) {
        buf_.insert_line(dest, s.substr(i));
        ++dest;
        break;
      }
      buf_.insert_line(dest, s.substr(i, nl - i));
      ++dest;
      i = nl + 1;
    }
    row_ = first < buf_.nlines() ? first : buf_.nlines() - 1;
    col_ = 0;
    set_curswant();
    return;
  }
  size_t i = 0;
  while (i < s.size()) {
    size_t nl = s.find('\n', i);
    if (nl == std::string::npos) {
      buf_.insert_str(row_, col_, s.substr(i));
      col_ += s.size() - i;
      break;
    }
    buf_.insert_str(row_, col_, s.substr(i, nl - i));
    col_ += nl - i;
    buf_.split(row_, col_);
    row_ += 1;
    col_ = 0;
    i = nl + 1;
  }
  set_curswant();
}

bool Editor::op_line(char op) {
  if (buf_.nlines() == 0) return true;
  int n = repeat();
  count_ = 0;
  op_pending_ = 0;
  inner_pending_ = false;
  size_t a = row_;
  if (a >= buf_.nlines()) a = buf_.nlines() - 1;
  size_t count = static_cast<size_t>(n);
  if (a + count > buf_.nlines()) count = buf_.nlines() - a;
  std::string s;
  for (size_t i = 0; i < count; ++i) {
    s += buf_.line(a + i);
    s += '\n';
  }
  if (op == 'd') snapshot();
  if (op == 'd') {
    last_.kind = 'd';
    last_.op = 'd';
    last_.inner = false;
    last_.sel = false;
    last_.count = n;
  }
  reg_ = s;
  reg_line_ = true;
  if (op == 'd') {
    buf_.erase_lines(a, count);
    row_ = a;
    if (row_ >= buf_.nlines()) row_ = buf_.nlines() - 1;
    col_ = 0;
    set_curswant();
  }
  clear_sel();
  return true;
}

bool Editor::shift_indent(bool left) {
  if (buf_.binary()) {
    msg_ = "binary";
    op_pending_ = 0;
    count_ = 0;
    return true;
  }
  remember_change(left ? '<' : '>');
  snapshot();
  size_t a = row_, b = row_;
  if (sel_on_) {
    size_t ac, bc;
    sel_bounds(&a, &ac, &b, &bc);
  } else if (op_pending_ == '>' || op_pending_ == '<') {
    int n = repeat();
    if (n > 1) {
      size_t last = a + static_cast<size_t>(n) - 1;
      if (last >= buf_.nlines()) last = buf_.nlines() - 1;
      b = last;
    }
  }
  op_pending_ = 0;
  count_ = 0;
  std::string unit = indent_unit();
  int sw = shiftwidth();
  for (size_t r = a; r <= b && r < buf_.nlines(); ++r) {
    std::string ln = buf_.line(r);
    if (!left) {
      buf_.set_line(r, unit + ln);
      continue;
    }
    if (ln.empty()) continue;
    if (ln[0] == '\t') {
      ln.erase(0, 1);
      buf_.set_line(r, std::move(ln));
      continue;
    }
    size_t n = 0;
    int w = 0;
    while (n < ln.size() && ln[n] == ' ' && w < sw) {
      ++n;
      ++w;
    }
    if (n) {
      ln.erase(0, n);
      buf_.set_line(r, std::move(ln));
    }
  }
  if (sel_on_) {
    if (!left) {
      sel_col_ += unit.size();
      col_ += unit.size();
    } else {
      size_t n = unit.size();
      if (sel_col_ >= n) sel_col_ -= n;
      else sel_col_ = 0;
      if (col_ >= n) col_ -= n;
      else col_ = 0;
    }
  } else {
    if (!left) col_ += unit.size();
    else if (col_ >= unit.size()) col_ -= unit.size();
    else col_ = 0;
  }
  set_curswant();
  wrap_w_ = -1;
  return true;
}

bool Editor::yank_sel(bool to_clip, bool cut) {
  if (!sel_on_) {
    msg_ = "no selection";
    return true;
  }
  std::string s = sel_text();
  if (cut) snapshot();
  if (to_clip) {
    term_.copy_clipboard(s);
    msg_ = "copied";
  } else {
    reg_ = s;
    reg_line_ = sel_line_;
  }
  if (cut) delete_sel();
  else clear_sel();
  return true;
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
  int y0 = text_top();
  int inner_h = text_inner_h();
  int row_i = my - y0;
  if (row_i < 0 || row_i >= inner_h) return false;
  int vis = top_ + row_i;
  int x0 = text_x0();
  int xoff = mx - x0;
  if (xoff < 0) xoff = 0;
  pos_from_vis(vis, xoff, out_row, out_col);
  return true;
}

bool Editor::handle_buffer_mouse() {
  Term::Mouse m;
  if (!term_.last_mouse(&m)) return true;
  int inner_h = text_inner_h();
  if (m.press && !m.motion && m.button == 0 && m.y == 0 && show_tabs() && click_tab(m.x))
    return true;
  if (m.button == 64) {
    if (top_ > 0) --top_;
    int vis = 0, xoff = 0;
    vis_at(row_, col_, &vis, &xoff);
    if (vis >= top_ + inner_h) pos_from_vis(top_ + inner_h - 1, xoff, &row_, &col_);
    return true;
  }
  if (m.button == 65) {
    int max_top = vis_count() - inner_h;
    if (max_top < 0) max_top = 0;
    if (top_ < max_top) ++top_;
    int vis = 0, xoff = 0;
    vis_at(row_, col_, &vis, &xoff);
    if (vis < top_) pos_from_vis(top_, xoff, &row_, &col_);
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
    sel_on_ = false;
    sel_line_ = false;
    sel_row_ = r;
    sel_col_ = c;
    mouse_drag_ = true;
    set_curswant();
    return true;
  }
  if (m.motion && (mouse_drag_ || m.press)) {
    if (!mouse_drag_) {
      sel_row_ = r;
      sel_col_ = c;
    }
    row_ = r;
    col_ = c;
    sel_on_ = (r != sel_row_ || c != sel_col_);
    sel_line_ = false;
    mouse_drag_ = true;
    set_curswant();
    return true;
  }
  if (!m.press) mouse_drag_ = false;
  return true;
}

void Editor::arm_space() {
  space_pending_ = true;
  clock_gettime(CLOCK_MONOTONIC, &space_t0_);
}

void Editor::draw_which_key() {
  if (!space_pending_ || mode_ != Mode::Normal) return;
  timespec now {};
  clock_gettime(CLOCK_MONOTONIC, &now);
  long ms = (now.tv_sec - space_t0_.tv_sec) * 1000L +
            (now.tv_nsec - space_t0_.tv_nsec) / 1000000L;
  if (ms < 300) return;
  static const HelpItem kSpace[] = {
      {"", "e", "file tree"},     {"󰈞", "p", "find files"}, {"󰍉", "f", "words in files"},
      {"󰍉", "l", "words in buffer"}, {"󰓻", "g", "go to def"},  {"󰁮", "b", "tag back"},
      {"󰈙", "o", "outline"},       {"", "j", "git diff"},   {"󰯌", "v", "vsplit"},
      {"󰯌", "w", "other pane"},    {"", "t", "terminal"},   {"󰚩", "k", "agent"},
      {"󰋖", "h", "help"},          {nullptr, nullptr, nullptr},
  };
  int n = 0;
  while (kSpace[n].icon) ++n;
  const int cols = term_.cols();
  const int rows = term_.rows();
  const int inner_w = cols - 2 * kPadH - 2;
  if (inner_w < 20) return;
  int col_w = 22;
  int ncolon = inner_w / (col_w + 1);
  if (ncolon < 1) ncolon = 1;
  if (ncolon > 4) ncolon = 4;
  int nrows = (n + ncolon - 1) / ncolon;
  Box b;
  b.h = nrows + 2;
  b.w = cols - 2 * kPadH;
  b.x = kPadH;
  b.y = rows - kPadV - kFooter - b.h;
  if (b.y < kPadV) b.y = kPadV;
  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  draw_box_frame(term_, b, " SPACE ", border, bg);
  int fit = (b.w - 4) / ncolon;
  if (fit < col_w) col_w = fit;
  if (col_w < 14) col_w = std::max(12, fit);
  for (int i = 0; i < n; ++i) {
    int c = i / nrows;
    int r = i % nrows;
    int x = b.x + 2 + c * col_w;
    int y = b.y + 1 + r;
    const HelpItem& it = kSpace[i];
    clip_put(term_, y, x, 3, it.icon, kTheme.accent, bg, false);
    clip_put(term_, y, x + 3, 2, it.key, kTheme.accent, bg, false);
    int dw = col_w - 6;
    if (dw < 4) dw = 4;
    clip_put(term_, y, x + 6, dw, it.desc, kTheme.text_secondary, bg, false);
  }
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
    if (k == 'j' || k == 'J') {
      msg_.clear();
      open_diff();
      return true;
    }
    if (k == 'g' || k == 'G') {
      msg_.clear();
      return jump_tag();
    }
    if (k == 'b' || k == 'B') {
      msg_.clear();
      return jump_back();
    }
    if (k == 'h' || k == 'H') {
      msg_.clear();
      open_help();
      return true;
    }
    if (k == 'o' || k == 'O') {
      msg_.clear();
      open_outline();
      return true;
    }
    if (k == 'v' || k == 'V') {
      msg_.clear();
      toggle_split();
      return true;
    }
    if (k == 'w' || k == 'W') {
      msg_.clear();
      if (split_ && other_live_) {
        swap_with_other();
        pane_ = 1 - pane_;
        wrap_w_ = -1;
      }
      return true;
    }
    if (k == ' ') {
      arm_space();
      return true;
    }
    // Space was a leader, not an insert. Drop the follow-up if it is not E.
    if (k == Term::kKeyEsc) return true;
  }
  if (g_pending_) {
    g_pending_ = false;
    if (k == 'g') {
      msg_.clear();
      row_ = 0;
      col_ = byte_col(buf_.line(row_), curswant_);
      return true;
    }
    if (k == 'c') {
      msg_.clear();
      return toggle_comment();
    }
    if (k == Term::kKeyEsc) return true;
  }
  msg_.clear();
  if (k == ' ') {
    arm_space();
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
    hl_len_ = 0;
    g_pending_ = false;
    count_ = 0;
    op_pending_ = 0;
    inner_pending_ = false;
    return true;
  }
  if (k >= '1' && k <= '9' && !op_pending_) {
    count_ = count_ * 10 + (k - '0');
    return true;
  }
  if (k == '0' && count_ > 0) {
    count_ = count_ * 10;
    return true;
  }
  if (op_pending_) {
    char op = op_pending_;
    if (k == 'i') {
      inner_pending_ = true;
      return true;
    }
    if (k == 'w') {
      int n = repeat();
      bool inner = inner_pending_;
      last_.kind = op;
      last_.op = 0;
      last_.inner = inner;
      last_.sel = false;
      last_.count = n;
      last_.text.clear();
      count_ = 0;
      op_pending_ = 0;
      inner_pending_ = false;
      for (int i = 0; i < n; ++i) op_word(op, inner);
      return true;
    }
    if ((k == 'd' && op == 'd') || (k == 'y' && op == 'y')) return op_line(op);
    if ((k == '>' && op == '>') || (k == '<' && op == '<')) return shift_indent(op == '<');
    op_pending_ = 0;
    inner_pending_ = false;
    count_ = 0;
  }
  if (k == 'i' || k == 'a' || k == 'I' || k == 'A' || k == 'o' || k == 'O') {
    if (buf_.binary()) {
      msg_ = "binary";
      return true;
    }
  }
  if (k == 'i') {
    hl_len_ = 0;
    snapshot();
    insert_rec_.clear();
    insert_from_ = 'i';
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'a') {
    snapshot();
    move_right();
    insert_rec_.clear();
    insert_from_ = 'a';
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'o') {
    snapshot();
    std::string lead = is_code_ft(buf_.filetype()) ? next_code_indent(buf_.line(row_))
                                                  : indent_lead(buf_.line(row_));
    buf_.split(row_, buf_.line(row_).size());
    row_ += 1;
    col_ = 0;
    apply_auto_indent(lead);
    insert_rec_.clear();
    insert_from_ = 'o';
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'O') {
    snapshot();
    std::string lead;
    if (is_code_ft(buf_.filetype()) && row_ > 0)
      lead = next_code_indent(buf_.line(row_ - 1));
    else
      lead = indent_lead(buf_.line(row_));
    buf_.split(row_, 0);
    col_ = 0;
    apply_auto_indent(lead);
    insert_rec_.clear();
    insert_from_ = 'O';
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'I') {
    snapshot();
    col_ = 0;
    insert_rec_.clear();
    insert_from_ = 'I';
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'A') {
    snapshot();
    col_ = buf_.line(row_).size();
    insert_rec_.clear();
    insert_from_ = 'A';
    mode_ = Mode::Insert;
    return true;
  }
  if (k == 'h' || k == Term::kKeyLeft) {
    int n = repeat();
    count_ = 0;
    for (int i = 0; i < n; ++i) move_left();
    return true;
  }
  if (k == 'l' || k == Term::kKeyRight) {
    int n = repeat();
    count_ = 0;
    for (int i = 0; i < n; ++i) move_right();
    return true;
  }
  if (k == 'j' || k == Term::kKeyDown) {
    int n = repeat();
    count_ = 0;
    for (int i = 0; i < n; ++i) move_down();
    return true;
  }
  if (k == 'k' || k == Term::kKeyUp) {
    int n = repeat();
    count_ = 0;
    for (int i = 0; i < n; ++i) move_up();
    return true;
  }
  if (k == 'g') {
    g_pending_ = true;
    return true;
  }
  if (k == 'G') {
    if (buf_.nlines() == 0) return true;
    if (count_ > 0) {
      size_t dest = static_cast<size_t>(count_);
      if (dest < 1) dest = 1;
      if (dest > buf_.nlines()) dest = buf_.nlines();
      row_ = dest - 1;
      count_ = 0;
    } else {
      row_ = buf_.nlines() - 1;
    }
    col_ = byte_col(buf_.line(row_), curswant_);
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
    if (sel_on_) {
      remember_change('d');
      return yank_sel(false, true);
    }
    int n = repeat();
    remember_change('x');
    count_ = 0;
    snapshot();
    for (int i = 0; i < n; ++i) buf_.erase(row_, col_);
    set_curswant();
    return true;
  }
  if (k == '~') return toggle_case();
  if (k == '.') {
    g_pending_ = false;
    return repeat_last();
  }
  if (k == 'y') {
    if (sel_on_) return yank_sel(false, false);
    op_pending_ = 'y';
    return true;
  }
  if (k == 'd') {
    if (sel_on_) {
      remember_change('d');
      return yank_sel(false, true);
    }
    op_pending_ = 'd';
    return true;
  }
  if (k == '>') {
    if (sel_on_) {
      op_pending_ = 0;
      return shift_indent(false);
    }
    op_pending_ = '>';
    return true;
  }
  if (k == '<') {
    if (sel_on_) {
      op_pending_ = 0;
      return shift_indent(true);
    }
    op_pending_ = '<';
    return true;
  }
  if (k == 'u') return undo_last();
  if (k == Term::kKeyCtrlR) return redo_last();
  if (k == 'c') {
    if (sel_on_) {
      yank_sel(false, true);
      insert_rec_.clear();
      insert_from_ = 'c';
      mode_ = Mode::Insert;
      return true;
    }
    op_pending_ = 'c';
    return true;
  }
  if (k == 'w' && !op_pending_) {
    int n = repeat();
    count_ = 0;
    for (int i = 0; i < n; ++i) {
      size_t r = row_, c = col_;
      word_end(&r, &c, false);
      row_ = r;
      col_ = c;
    }
    set_curswant();
    return true;
  }
  if (k == 'p') {
    remember_change('p');
    last_.linewise = reg_line_;
    paste_text(reg_, reg_line_);
    return true;
  }
  if (k == Term::kKeyCtrlC) return yank_sel(true, false);
  if (k == Term::kKeyCtrlV) {
    paste_text(term_.paste_clipboard(), false);
    return true;
  }
  if (k == Term::kKeyPaste) {
    paste_text(term_.last_paste(), false);
    return true;
  }
  if (k == '/') {
    mode_ = Mode::Search;
    cmd_.clear();
    search_fwd_ = true;
    search_word_ = false;
    return true;
  }
  if (k == '*') return search_word(true);
  if (k == '#') return search_word(false);
  if (k == 'n') return search_next(true);
  if (k == 'N') return search_next(false);
  if (k == ':') {
    mode_ = Mode::Command;
    cmd_.clear();
    return true;
  }
  if (k == Term::kKeyCtrlD) {
    int jump = std::max(1, text_inner_h() / 2);
    int vis = 0, xoff = 0;
    vis_at(row_, col_, &vis, &xoff);
    pos_from_vis(vis + jump, curswant_, &row_, &col_);
    return true;
  }
  if (k == Term::kKeyCtrlU) {
    int jump = std::max(1, text_inner_h() / 2);
    int vis = 0, xoff = 0;
    vis_at(row_, col_, &vis, &xoff);
    pos_from_vis(vis - jump, curswant_, &row_, &col_);
    return true;
  }
  return true;
}

bool Editor::handle_insert(int k) {
  if (k == Term::kKeyEsc) {
    if (insert_from_) {
      char from = insert_from_;
      bool inner = last_.inner;
      last_.kind = from == 'c' ? 'c' : 'i';
      last_.text = insert_rec_;
      last_.count = 1;
      last_.sel = false;
      last_.inner = inner;
      if (from == 'c') last_.op = 0;
      insert_from_ = 0;
      insert_rec_.clear();
    }
    mode_ = Mode::Normal;
    if (col_ > 0) col_ = utf8_prev(buf_.line(row_), col_);
    set_curswant();
    sync_splash();
    return true;
  }
  if (k == Term::kKeyEnter) {
    if (insert_from_) insert_rec_ += '\n';
    return insert_newline();
  }
  if (k == Term::kKeyTab) return complete();
  if (k == Term::kKeyBackspace) {
    if (is_code_ft(buf_.filetype()) && col_ > 0 && col_ < buf_.line(row_).size()) {
      const std::string& ln = buf_.line(row_);
      char a = ln[col_ - 1];
      char b = ln[col_];
      if ((a == '(' && b == ')') || (a == '[' && b == ']') || (a == '{' && b == '}') ||
          (a == '"' && b == '"') || (a == '\'' && b == '\'')) {
        buf_.erase(row_, col_);
        buf_.backspace(&row_, &col_);
        set_curswant();
        return true;
      }
    }
    if (insert_from_ && !insert_rec_.empty()) {
      size_t p = utf8_prev(insert_rec_, insert_rec_.size());
      insert_rec_.resize(p);
    }
    if (outdent_backspace()) return true;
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
  if (k == Term::kKeyCtrlC) return yank_sel(true, false);
  if (k == Term::kKeyCtrlV) {
    paste_text(term_.paste_clipboard(), false);
    return true;
  }
  if (k == Term::kKeyPaste) {
    paste_text(term_.last_paste(), false);
    return true;
  }
  if (k >= 32 && k < 0x110000) {
    if (skip_close(static_cast<char32_t>(k))) return true;
    if (k == '}' && is_code_ft(buf_.filetype()) && col_ > 0) {
      const std::string& ln = buf_.line(row_);
      bool only_ws = true;
      for (size_t i = 0; i < col_ && i < ln.size(); ++i) {
        if (ln[i] != ' ' && ln[i] != '\t') {
          only_ws = false;
          break;
        }
      }
      if (only_ws && col_ <= ln.size()) {
        std::string unit = indent_unit();
        if (col_ >= unit.size() && ln.compare(col_ - unit.size(), unit.size(), unit) == 0) {
          for (size_t i = 0; i < unit.size(); ++i) buf_.backspace(&row_, &col_);
        }
      }
    }
    if (insert_from_) {
      char enc[4];
      size_t n = utf8_encode(static_cast<char32_t>(k), enc);
      insert_rec_.append(enc, n);
    }
    if (insert_pair(static_cast<char32_t>(k))) {
      if (insert_from_) {
        if (k == '(') insert_rec_ += ')';
        else if (k == '[') insert_rec_ += ']';
        else if (k == '{') insert_rec_ += '}';
        else if (k == '"' || k == '\'') insert_rec_ += static_cast<char>(k);
      }
      return true;
    }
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
  if (save_ask_pending_) {
    if (k == Term::kKeyEsc) {
      save_ask_pending_ = false;
      after_save_ = AfterSave::Stay;
      mode_ = Mode::Normal;
      cmd_.clear();
      sync_splash();
      return true;
    }
    if (k == 'y' || k == 'Y') {
      save_ask_pending_ = false;
      if (buf_.path().empty()) {
        ask_save_name(after_save_);
        return true;
      }
      if (buf_.binary()) {
        msg_ = "binary, not written";
        mode_ = Mode::Normal;
        return true;
      }
      if (!buf_.save()) {
        msg_ = "write failed";
        mode_ = Mode::Normal;
        return true;
      }
      return apply_after_save(false);
    }
    if (k == 'n' || k == 'N') return apply_after_save(true);
    return true;
  }
  if (k == Term::kKeyEsc) {
    mode_ = Mode::Normal;
    cmd_.clear();
    name_pending_ = false;
    after_save_ = AfterSave::Stay;
    sync_splash();
    return true;
  }
  if (k == Term::kKeyEnter) {
    if (mode_ == Mode::Search) {
      search_ = cmd_;
      cmd_.clear();
      mode_ = Mode::Normal;
      sync_splash();
      if (search_.empty()) return true;
      size_t r = row_, c = col_;
      if (c < buf_.line(r).size()) c = utf8_next(buf_.line(r), c);
      if (!search_from(r, c, search_fwd_, true)) {
        msg_ = "no match";
        return true;
      }
      show_search_count();
      return true;
    }
    if (name_pending_) return commit_save_name() || !want_quit_;
    bool ok = do_command(cmd_);
    if (name_pending_ || save_ask_pending_) {
      cmd_.clear();
      return true;
    }
    cmd_.clear();
    if (!want_quit_ && mode_ == Mode::Command) {
      mode_ = Mode::Normal;
      sync_splash();
    }
    return ok || !want_quit_;
  }
  if (k == Term::kKeyBackspace) {
    if (!cmd_.empty()) {
      size_t p = utf8_prev(cmd_, cmd_.size());
      cmd_.resize(p);
    } else {
      mode_ = Mode::Normal;
      name_pending_ = false;
      after_save_ = AfterSave::Stay;
      sync_splash();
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

void Editor::ask_save_name(AfterSave after) {
  name_pending_ = true;
  save_ask_pending_ = false;
  after_save_ = after;
  mode_ = Mode::Command;
  cmd_.clear();
  msg_.clear();
}

void Editor::begin_save_ask(AfterSave after) {
  save_ask_pending_ = true;
  name_pending_ = false;
  after_save_ = after;
  mode_ = Mode::Command;
  cmd_.clear();
  msg_.clear();
}

bool Editor::apply_after_save(bool discard) {
  AfterSave after = after_save_;
  after_save_ = AfterSave::Stay;
  save_ask_pending_ = false;
  name_pending_ = false;
  cmd_.clear();
  if (after == AfterSave::Stay) {
    mode_ = Mode::Normal;
    sync_splash();
    if (!discard) msg_ = "written";
    return true;
  }
  if (after == AfterSave::New) {
    new_scratch(!discard);
    mode_ = Mode::Normal;
    if (!discard) msg_ = "written";
    return true;
  }
  if (after == AfterSave::Exit) {
    want_quit_ = true;
    return true;
  }
  if (after == AfterSave::Close) {
    bool ok = close_buf(discard);
    if (!want_quit_) {
      mode_ = Mode::Normal;
      sync_splash();
    }
    return ok;
  }
  if (discard) {
    if (split_ && other_live_) {
      swap_with_other();
      split_ = false;
      other_live_ = false;
      pane_ = 0;
      wrap_w_ = -1;
      mode_ = Mode::Normal;
      sync_splash();
      return true;
    }
    if (has_other_bufs()) {
      bool ok = close_buf(true);
      if (!want_quit_) {
        mode_ = Mode::Normal;
        sync_splash();
      }
      return ok;
    }
    want_quit_ = true;
    return true;
  }
  if (split_ && other_live_) stash_buf();
  bool ok = quit_if_ok();
  if (!want_quit_ && !save_ask_pending_ && !name_pending_) {
    mode_ = Mode::Normal;
    sync_splash();
  }
  return ok;
}

bool Editor::commit_save_name() {
  std::string name = cmd_;
  while (!name.empty() && name.front() == ' ') name.erase(name.begin());
  while (!name.empty() && name.back() == ' ') name.pop_back();
  if (name.empty() || name == "." || name == ".." || name[0] == '/' ||
      name.find('/') != std::string::npos) {
    msg_ = "bad name";
    return true;
  }
  if (!buf_.save_as(name)) {
    msg_ = "write failed";
    return true;
  }
  return apply_after_save(false);
}

bool Editor::has_other_bufs() const {
  for (const auto& s : bufs_) {
    if (buf_.path().empty() || s.buf.path() != buf_.path()) return true;
  }
  return false;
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
  if (cmd == "google") {
    set_indent(2);
    return true;
  }
  if (cmd == "linux") {
    set_indent(8);
    return true;
  }
  if (cmd == "q") return quit_if_ok();
  if (cmd == "q!") {
    if (split_ && other_live_) {
      split_ = false;
      other_live_ = false;
      pane_ = 0;
      wrap_w_ = -1;
      return true;
    }
    if (has_other_bufs()) return close_buf(true);
    want_quit_ = true;
    return true;
  }
  if (cmd == "qa") {
    if (buf_.dirty() || (split_ && other_live_ && other_.buf.dirty())) {
      msg_ = "no write since last change (:qa! to quit)";
      return true;
    }
    for (const auto& s : bufs_) {
      if (s.buf.dirty()) {
        msg_ = "no write since last change (:qa! to quit)";
        return true;
      }
    }
    want_quit_ = true;
    return true;
  }
  if (cmd == "qa!") {
    want_quit_ = true;
    return true;
  }
  if (cmd == "w") {
    if (buf_.binary()) {
      msg_ = "binary, not written";
      return true;
    }
    if (buf_.path().empty()) {
      ask_save_name(AfterSave::Stay);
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
      ask_save_name(AfterSave::Exit);
      return true;
    }
    if (!buf_.save()) {
      msg_ = "write failed";
      return true;
    }
    want_quit_ = true;
    return true;
  }
  if (cmd == "n" || cmd == "new") {
    if (buf_.dirty()) {
      if (buf_.path().empty()) begin_save_ask(AfterSave::New);
      else msg_ = "no write since last change";
      return true;
    }
    new_scratch();
    return true;
  }
  if (cmd == "ls") {
    open_bufs();
    return true;
  }
  if (cmd == "bd" || cmd == "bd!") return close_buf(cmd == "bd!");
  if (cmd == "vs" || cmd == "vsplit") {
    toggle_split();
    return true;
  }
  if (cmd.rfind("e ", 0) == 0) {
    std::string path = cmd.substr(2);
    if (is_compressed(path)) {
      msg_ = "compressed, not opened";
      return true;
    }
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
  sync_splash();
  msg_ = std::to_string(n) + " substitutions";
  return true;
}

bool Editor::handle_subst(int k) {
  if (k == Term::kKeyMouse) return true;
  if (k == 'y' || k == 'Y') return apply_subst();
  if (k == 'n' || k == 'N' || k == Term::kKeyEsc) {
    subst_hits_.clear();
    mode_ = Mode::Normal;
    sync_splash();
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

std::string Editor::ident_at_cursor() const {
  if (buf_.nlines() == 0) return {};
  const std::string& ln = buf_.line(row_);
  if (ln.empty()) return {};
  size_t i = col_;
  if (i > ln.size()) i = ln.size();
  auto is_id = [](unsigned char c) {
    return std::isalnum(c) || c == '_' || c == '$';
  };
  if (i == ln.size() || !is_id(static_cast<unsigned char>(ln[i]))) {
    if (i == 0) return {};
    --i;
  }
  if (!is_id(static_cast<unsigned char>(ln[i]))) return {};
  size_t a = i;
  while (a > 0 && is_id(static_cast<unsigned char>(ln[a - 1]))) --a;
  size_t b = i + 1;
  while (b < ln.size() && is_id(static_cast<unsigned char>(ln[b]))) ++b;
  return ln.substr(a, b - a);
}

int Editor::line_of_pattern(const std::string& path, const std::string& pat) const {
  if (pat.empty()) return 0;
  if (!buf_.path().empty() && buf_.path() == path) {
    for (size_t i = 0; i < buf_.nlines(); ++i) {
      if (buf_.line(i).find(pat) != std::string::npos) return static_cast<int>(i + 1);
    }
    return 0;
  }
  std::ifstream in(path);
  if (!in) return 0;
  std::string line;
  int n = 0;
  while (std::getline(in, line)) {
    ++n;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.find(pat) != std::string::npos) return n;
  }
  return 0;
}

bool Editor::jump_tag() {
  std::string name = ident_at_cursor();
  if (name.empty()) {
    msg_ = "no identifier";
    return true;
  }
  if (tags_.empty() && !tags_.load()) {
    msg_ = tags_.error().empty() ? "no tags file" : tags_.error();
    return true;
  }
  auto hits = tags_.find(name);
  if (hits.empty()) {
    tags_.clear();
    if (!tags_.load()) {
      msg_ = "tag not found: " + name;
      return true;
    }
    hits = tags_.find(name);
  }
  if (hits.empty()) {
    msg_ = "tag not found: " + name;
    return true;
  }
  if (hits.size() > 1) {
    open_tag_hits(name, hits);
    return true;
  }
  apply_tag(hits[0]);
  return true;
}

void Editor::apply_tag(const TagHit& h) {
  int line = h.line;
  if (line <= 0) line = line_of_pattern(h.path, h.pattern);
  if (buf_.dirty() && buf_.path() != h.path) {
    msg_ = "no write since last change";
    return;
  }
  jumps_.push_back({buf_.path(), row_, col_});
  if (buf_.path() != h.path) {
    if (!open(h.path)) {
      jumps_.pop_back();
      msg_ = "cannot open " + h.path;
      return;
    }
  }
  if (line > 0) {
    size_t n = buf_.nlines();
    if (n == 0) n = 1;
    size_t dest = static_cast<size_t>(line);
    if (dest < 1) dest = 1;
    if (dest > n) dest = n;
    row_ = dest - 1;
  } else {
    row_ = 0;
  }
  col_ = 0;
  const std::string& ln = buf_.line(row_);
  auto pos = ln.find(h.name);
  if (pos != std::string::npos) col_ = pos;
  size_t len = h.name.empty() ? ln.size() : h.name.size();
  set_jump_hl(row_, col_, len);
  center_on_row();
  set_curswant();
}

void Editor::open_tag_hits(const std::string& name, const std::vector<TagHit>& hits) {
  std::vector<FindHit> fh;
  fh.reserve(hits.size());
  for (const auto& t : hits) {
    FindHit h;
    h.kind = FindHit::Word;
    h.path = t.path;
    int line = t.line;
    if (line <= 0) line = line_of_pattern(t.path, t.pattern);
    h.line = line;
    auto sl = t.path.find_last_of('/');
    std::string base = sl == std::string::npos ? t.path : t.path.substr(sl + 1);
    h.label = base;
    if (line > 0) h.label += ":" + std::to_string(line);
    h.col = 0;
    h.len = static_cast<int>(t.name.size());
    fh.push_back(std::move(h));
  }
  finder_.open_tags(name, std::move(fh));
  find_sel_ = 0;
  find_top_ = 0;
  mode_ = Mode::Find;
}

bool Editor::jump_back() {
  if (jumps_.empty()) {
    msg_ = "tag stack empty";
    return true;
  }
  Jump j = jumps_.back();
  jumps_.pop_back();
  if (buf_.dirty() && buf_.path() != j.path) {
    jumps_.push_back(j);
    msg_ = "no write since last change";
    return true;
  }
  if (!j.path.empty() && buf_.path() != j.path) {
    if (!open(j.path)) {
      msg_ = "cannot open";
      return true;
    }
  }
  row_ = j.row;
  col_ = j.col;
  set_curswant();
  return true;
}

void Editor::open_diff() {
  space_pending_ = false;
  if (!diff_.open()) {
    msg_ = diff_.error().empty() ? "no changes" : diff_.error();
    return;
  }
  diff_.load_path(buf_.path(), buf_.lines());
  diff_top_ = diff_.first_change();
  diff_left_ = 0;
  diff_file_top_ = 0;
  diff_commit_top_ = 0;
  diff_sel_a_ = diff_sel_b_ = -1;
  diff_drag_ = false;
  mode_ = Mode::Diff;
}

void Editor::draw_diff() {
  if (mode_ != Mode::Diff) return;
  Box list, commits, left, right;
  diff_boxes(term_.rows(), term_.cols(), &list, &commits, &left, &right);
  const Rgb border = kTheme.accent;
  const Rgb bg = kTheme.bg_dark;
  constexpr int kPad = 1;
  const Rgb del_bg = {48, 22, 24};
  const Rgb add_bg = {22, 42, 30};

  auto pane_bg = [&](DiffRow::Kind k) {
    if (k == DiffRow::Del) return del_bg;
    if (k == DiffRow::Add) return add_bg;
    return bg;
  };
  auto pane_fg = [&](DiffRow::Kind k) {
    if (k == DiffRow::Del) return kTheme.error;
    if (k == DiffRow::Add) return kTheme.success;
    if (k == DiffRow::Gap) return kTheme.gray_dim;
    return kTheme.text_secondary;
  };

  if (list.w >= 6 && list.h >= 3) {
    draw_box_frame(term_, list, " FILES ", border, bg);
    const int tx = list.x + 1 + kPad;
    const int inner_w = list.w - 2 - kPad;
    const int inner_h = list.h - 2;
    size_t sel = diff_.sel();
    int max_file_top = static_cast<int>(diff_.size()) - inner_h;
    if (max_file_top < 0) max_file_top = 0;
    if (diff_file_top_ > max_file_top) diff_file_top_ = max_file_top;
    if (diff_file_top_ < 0) diff_file_top_ = 0;
    for (int i = 0; i < inner_h; ++i) {
      size_t idx = static_cast<size_t>(diff_file_top_ + i);
      int y = list.y + 1 + i;
      bool here = idx == sel && idx < diff_.size();
      Rgb row_bg = bg;
      if (idx >= diff_.size()) continue;
      const DiffFile& f = diff_.file(idx);
      char mark = f.status;
      std::string name = f.path;
      auto sl = name.find_last_of('/');
      if (sl != std::string::npos) name = name.substr(sl + 1);
      std::string line = std::string(1, mark) + " " + name;
      Rgb fg = mark == 'D'   ? kTheme.error
               : mark == 'A' ? kTheme.success
               : mark == '?' ? kTheme.gray_dim
                             : kTheme.text_secondary;
      if (here) {
        fg = kTheme.text_primary;
        draw_sel_chip(term_, y, tx, inner_w, line, fg, row_bg);
      } else {
        clip_put(term_, y, tx, inner_w, line, fg, row_bg, false);
      }
    }
  }

  if (commits.w >= 6 && commits.h >= 3) {
    draw_box_frame(term_, commits, " COMMITS ", border, bg);
    const int tx = commits.x + 1 + kPad;
    const int inner_w = commits.w - 2 - kPad;
    const int inner_h = commits.h - 2;
    const auto& log = diff_.commits();
    int max_top = static_cast<int>(log.size()) - inner_h;
    if (max_top < 0) max_top = 0;
    if (diff_commit_top_ > max_top) diff_commit_top_ = max_top;
    if (diff_commit_top_ < 0) diff_commit_top_ = 0;
    for (int i = 0; i < inner_h; ++i) {
      size_t idx = static_cast<size_t>(diff_commit_top_ + i);
      if (idx >= log.size()) break;
      clip_put(term_, commits.y + 1 + i, tx, inner_w, log[idx], kTheme.text_secondary, bg, false);
    }
  }

  const std::vector<DiffRow>& rows = diff_.rows();
  int inner_h = std::min(left.h, right.h) - 2;
  if (inner_h < 1) inner_h = 1;
  int max_top = static_cast<int>(rows.size()) - inner_h;
  if (max_top < 0) max_top = 0;
  if (diff_top_ > max_top) diff_top_ = max_top;
  if (diff_top_ < 0) diff_top_ = 0;

  auto draw_pane = [&](Box b, bool is_left, const char* title) {
    if (b.w < 8 || b.h < 3) return;
    draw_box_frame(term_, b, title, border, bg);
    const int tx = b.x + 1;
    const int inner_w = b.w - 2;
    const int h = b.h - 2;
    for (int i = 0; i < h; ++i) {
      int y = b.y + 1 + i;
      size_t idx = static_cast<size_t>(diff_top_ + i);
      if (idx >= rows.size()) continue;
      const DiffRow& r = rows[idx];
      DiffRow::Kind kind = is_left ? r.left_kind : r.right_kind;
      int no = is_left ? r.left_no : r.right_no;
      const std::string& text = is_left ? r.left : r.right;
      Rgb row_bg = pane_bg(kind);
      Rgb row_fg = pane_fg(kind);
      int sa = diff_sel_a_, sb = diff_sel_b_;
      if (sa > sb) std::swap(sa, sb);
      bool hi = sa >= 0 && static_cast<int>(idx) >= sa && static_cast<int>(idx) <= sb;
      if (hi) row_bg = kTheme.bg_sel;
      if (inner_w > 0) term_.fill_row(y, tx, inner_w, row_bg);
      char num[12];
      if (no > 0)
        std::snprintf(num, sizeof(num), "%4d", no);
      else
        std::snprintf(num, sizeof(num), "    ");
      std::string mark = " ";
      if (kind == DiffRow::Del) mark = "-";
      else if (kind == DiffRow::Add)
        mark = "+";
      else if (kind == DiffRow::Gap)
        mark = " ";
      std::string rest;
      int skip = diff_left_;
      if (skip < static_cast<int>(text.size()))
        rest = text.substr(static_cast<size_t>(skip));
      clip_put(term_, y, tx, inner_w, num, kTheme.gray_dim, row_bg, false);
      int nx = display_width(num, std::strlen(num));
      int text_x = tx + nx;
      int text_w = inner_w - nx;
      if (text_w > 0)
        clip_put(term_, y, text_x, text_w, mark + rest, row_fg, row_bg, false);
      const std::vector<DiffHl>& hls = is_left ? r.left_hl : r.right_hl;
      if (!hls.empty() && text_w > 1 && !hi) {
        Rgb wash = mix_rgb(row_bg, kind == DiffRow::Del ? kTheme.error : kTheme.success, 1, 2);
        Rgb hfg = kTheme.text_primary;
        int mark_w = display_width(mark, mark.size());
        for (const DiffHl& h : hls) {
          if (h.b <= static_cast<size_t>(skip) || h.a >= text.size()) continue;
          size_t ha = h.a > static_cast<size_t>(skip) ? h.a - static_cast<size_t>(skip) : 0;
          size_t hb = h.b > static_cast<size_t>(skip) ? h.b - static_cast<size_t>(skip) : 0;
          if (hb > rest.size()) hb = rest.size();
          if (ha >= hb) continue;
          put_byte_hl(term_, y, text_x + mark_w, text_w - mark_w, rest, ha, hb, hfg, wash);
        }
      }
    }
  };

  draw_pane(left, true, " ORIGIN ");
  draw_pane(right, false, " MODIFIED ");
}

bool Editor::handle_diff_mouse() {
  Term::Mouse m;
  if (!term_.last_mouse(&m)) return true;
  Box list, commits, left, right;
  diff_boxes(term_.rows(), term_.cols(), &list, &commits, &left, &right);
  auto in_inner = [&](const Box& b) {
    return m.x > b.x && m.x < b.x + b.w - 1 && m.y > b.y && m.y < b.y + b.h - 1;
  };
  bool wheel_up = m.button == 64;
  bool wheel_dn = m.button == 65;
  if (wheel_up || wheel_dn) {
    if (in_inner(list)) {
      int inner_h = list.h - 2;
      if (inner_h < 1) inner_h = 1;
      int max_top = static_cast<int>(diff_.size()) - inner_h;
      if (max_top < 0) max_top = 0;
      if (wheel_up) {
        if (diff_file_top_ > 0) --diff_file_top_;
      } else if (diff_file_top_ < max_top) {
        ++diff_file_top_;
      }
      return true;
    }
    if (in_inner(commits)) {
      int inner_h = commits.h - 2;
      if (inner_h < 1) inner_h = 1;
      int max_top = static_cast<int>(diff_.commits().size()) - inner_h;
      if (max_top < 0) max_top = 0;
      if (wheel_up) {
        if (diff_commit_top_ > 0) --diff_commit_top_;
      } else if (diff_commit_top_ < max_top) {
        ++diff_commit_top_;
      }
      return true;
    }
    if (in_inner(left) || in_inner(right)) {
      if (m.shift) {
        if (wheel_up) {
          if (diff_left_ > 0) --diff_left_;
        } else {
          ++diff_left_;
        }
      } else if (wheel_up) {
        if (diff_top_ > 0) --diff_top_;
      } else {
        ++diff_top_;
      }
    }
    return true;
  }
  if (m.button != 0) return true;
  if (in_inner(list) && m.press && !m.motion) {
    int row = m.y - (list.y + 1);
    int inner_h = list.h - 2;
    if (row >= 0 && row < inner_h) {
      size_t idx = static_cast<size_t>(diff_file_top_ + row);
      if (idx < diff_.size()) {
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        bool dbl = idx == diff_click_idx_;
        if (dbl) {
          long ms = (now.tv_sec - diff_click_ts_.tv_sec) * 1000L +
                    (now.tv_nsec - diff_click_ts_.tv_nsec) / 1000000L;
          dbl = ms >= 0 && ms < 400;
        }
        diff_click_idx_ = idx;
        diff_click_ts_ = now;
        if (idx != diff_.sel()) {
          int keep_file_top = diff_file_top_;
          diff_.select(idx);
          diff_top_ = diff_.first_change();
          diff_left_ = 0;
          diff_sel_a_ = diff_sel_b_ = -1;
          diff_file_top_ = keep_file_top;
        }
        if (dbl) return open_diff_file();
      }
    }
    diff_drag_ = false;
    return true;
  }
  bool in_left = in_inner(left);
  bool in_right = in_inner(right);
  if (!in_left && !in_right && !diff_drag_) return true;
  Box pane = (diff_drag_ ? diff_drag_left_ : in_left) ? left : right;
  int li = diff_top_ + (m.y - (pane.y + 1));
  if (li < 0) li = 0;
  if (m.press && !m.motion) {
    diff_sel_a_ = diff_sel_b_ = li;
    diff_drag_ = true;
    diff_drag_left_ = in_left;
    return true;
  }
  if (m.motion && diff_drag_) {
    diff_sel_b_ = li;
    return true;
  }
  if (!m.press && diff_drag_) {
    diff_drag_ = false;
    int a = diff_sel_a_, b = diff_sel_b_;
    if (a > b) std::swap(a, b);
    std::string copied;
    const std::vector<DiffRow>& rows = diff_.rows();
    for (int i = a; i <= b; ++i) {
      if (i < 0 || i >= static_cast<int>(rows.size())) continue;
      const DiffRow& r = rows[static_cast<size_t>(i)];
      copied += diff_drag_left_ ? r.left : r.right;
      copied += '\n';
    }
    if (!copied.empty()) {
      term_.copy_clipboard(copied);
      msg_ = "copied";
    }
  }
  return true;
}

bool Editor::handle_diff(int k) {
  if (k == Term::kKeyMouse) return handle_diff_mouse();
  if (k == Term::kKeyEsc || k == 'q') {
    diff_.close();
    diff_sel_a_ = diff_sel_b_ = -1;
    diff_drag_ = false;
    mode_ = Mode::Normal;
    sync_splash();
    return true;
  }
  if (k == Term::kKeyDown || k == 'j') {
    ++diff_top_;
    return true;
  }
  if (k == Term::kKeyUp || k == 'k') {
    if (diff_top_ > 0) --diff_top_;
    return true;
  }
  if (k == Term::kKeyPgDn || k == Term::kKeyCtrlD) {
    diff_top_ += 16;
    return true;
  }
  if (k == Term::kKeyPgUp || k == Term::kKeyCtrlU) {
    diff_top_ -= 16;
    if (diff_top_ < 0) diff_top_ = 0;
    return true;
  }
  if (k == Term::kKeyRight || k == 'l') {
    ++diff_left_;
    return true;
  }
  if (k == Term::kKeyLeft || k == 'h') {
    if (diff_left_ > 0) --diff_left_;
    return true;
  }
  if (k == 'n' || k == 'N' || k == Term::kKeyTab) {
    if (!diff_.empty() && diff_.sel() + 1 < diff_.size()) {
      diff_.select(diff_.sel() + 1);
      diff_top_ = diff_.first_change();
      diff_left_ = 0;
      diff_sel_a_ = diff_sel_b_ = -1;
      int inner_h = 1;
      {
        Box list, commits, left, right;
        diff_boxes(term_.rows(), term_.cols(), &list, &commits, &left, &right);
        inner_h = list.h - 2;
        if (inner_h < 1) inner_h = 1;
      }
      int sel = static_cast<int>(diff_.sel());
      if (sel < diff_file_top_) diff_file_top_ = sel;
      if (sel >= diff_file_top_ + inner_h) diff_file_top_ = sel - inner_h + 1;
    }
    return true;
  }
  if (k == 'p' || k == 'P') {
    if (diff_.sel() > 0) {
      diff_.select(diff_.sel() - 1);
      diff_top_ = diff_.first_change();
      diff_left_ = 0;
      diff_sel_a_ = diff_sel_b_ = -1;
      int inner_h = 1;
      {
        Box list, commits, left, right;
        diff_boxes(term_.rows(), term_.cols(), &list, &commits, &left, &right);
        inner_h = list.h - 2;
        if (inner_h < 1) inner_h = 1;
      }
      int sel = static_cast<int>(diff_.sel());
      if (sel < diff_file_top_) diff_file_top_ = sel;
      if (sel >= diff_file_top_ + inner_h) diff_file_top_ = sel - inner_h + 1;
    }
    return true;
  }
  if (k == Term::kKeyCtrlC) {
    int a = diff_sel_a_, b = diff_sel_b_;
    if (a < 0) return true;
    if (a > b) std::swap(a, b);
    std::string copied;
    const std::vector<DiffRow>& rows = diff_.rows();
    for (int i = a; i <= b; ++i) {
      if (i < 0 || i >= static_cast<int>(rows.size())) continue;
      const DiffRow& r = rows[static_cast<size_t>(i)];
      copied += diff_drag_left_ ? r.left : r.right;
      copied += '\n';
    }
    if (!copied.empty()) {
      term_.copy_clipboard(copied);
      msg_ = "copied";
    }
    return true;
  }
  if (k == Term::kKeyEnter) return open_diff_file();
  return true;
}

bool Editor::open_diff_file() {
  if (diff_.empty()) {
    diff_.close();
    mode_ = Mode::Normal;
    sync_splash();
    return true;
  }
  const DiffFile& f = diff_.file(diff_.sel());
  if (f.status != 'D') {
    std::string p = diff_.disk_path(diff_.sel());
    if (p.empty()) p = f.path;
    if (buf_.dirty() && buf_.path() != p && buf_.path() != f.path) {
      msg_ = "no write since last change";
      return true;
    }
    open(p);
    row_ = col_ = 0;
    top_ = left_ = 0;
  }
  diff_.close();
  diff_sel_a_ = diff_sel_b_ = -1;
  diff_drag_ = false;
  mode_ = Mode::Normal;
  sync_splash();
  return true;
}

bool Editor::quit_if_ok() {
  if (split_ && other_live_) {
    if (buf_.dirty()) {
      begin_save_ask(AfterSave::ResumeQuit);
      return true;
    }
    swap_with_other();
    split_ = false;
    other_live_ = false;
    pane_ = 0;
    wrap_w_ = -1;
    return true;
  }
  if (buf_.dirty()) {
    begin_save_ask(has_other_bufs() ? AfterSave::Close : AfterSave::ResumeQuit);
    return true;
  }
  if (has_other_bufs()) return close_buf(false);
  want_quit_ = true;
  return true;
}

void Editor::set_curswant() {
  int vis = 0, xoff = 0;
  vis_at(row_, col_, &vis, &xoff);
  curswant_ = xoff;
}

void Editor::move_left() {
  if (col_ > 0) col_ = utf8_prev(buf_.line(row_), col_);
  else if (row_ > 0) {
    row_ -= 1;
    col_ = buf_.line(row_).size();
  }
  set_curswant();
}

void Editor::move_right() {
  const std::string& ln = buf_.line(row_);
  if (col_ < ln.size()) col_ = utf8_next(ln, col_);
  else if (row_ + 1 < buf_.nlines()) {
    row_ += 1;
    col_ = 0;
  }
  set_curswant();
}

void Editor::move_up() {
  int vis = 0, xoff = 0;
  vis_at(row_, col_, &vis, &xoff);
  if (vis <= 0) return;
  pos_from_vis(vis - 1, curswant_, &row_, &col_);
}

void Editor::move_down() {
  int vis = 0, xoff = 0;
  vis_at(row_, col_, &vis, &xoff);
  pos_from_vis(vis + 1, curswant_, &row_, &col_);
}
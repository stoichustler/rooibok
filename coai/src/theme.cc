#include "theme.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// GrokNight-ish: dark canvas, magenta accent. Compiled in.
const Theme kTheme = {
    {18, 18, 20},     // bg_base
    {36, 34, 40},     // bg_light
    {12, 12, 14},     // bg_dark
    {26, 24, 30},     // bg_raised
    {92, 64, 112},    // bg_sel
    {196, 92, 168},   // accent
    {232, 230, 227},  // text_primary
    {176, 172, 180},  // text_secondary
    {130, 126, 136},  // gray_dim
    {220, 80, 80},    // error
    {80, 180, 120},   // success
};

namespace {
int g_color = -1;

int detect_color() {
  const char* v = std::getenv("NO_COLOR");
  if (v && v[0]) return 0;
  const char* ct = std::getenv("COLORTERM");
  if (ct && (std::strstr(ct, "truecolor") || std::strstr(ct, "24bit"))) return 24;
  const char* term = std::getenv("TERM");
  if (term && std::strstr(term, "256")) return 8;
  if (ct) return 24;
  return 8;
}
}  // namespace

bool no_color() { return color_level() == 0; }

int color_level() {
  if (g_color < 0) g_color = detect_color();
  return g_color;
}

static int rgb_to_256(Rgb c) {
  if (c.r == c.g && c.g == c.b) {
    if (c.r < 8) return 16;
    if (c.r > 248) return 231;
    return 232 + (c.r - 8) * 24 / 247;
  }
  return 16 + 36 * (c.r * 5 / 255) + 6 * (c.g * 5 / 255) + (c.b * 5 / 255);
}

std::string sgr_reset() { return "\x1b[0m"; }

std::string sgr_fg(Rgb c) {
  if (no_color()) return {};
  char buf[32];
  if (color_level() >= 24) {
    std::snprintf(buf, sizeof(buf), "\x1b[38;2;%u;%u;%um", c.r, c.g, c.b);
  } else {
    std::snprintf(buf, sizeof(buf), "\x1b[38;5;%dm", rgb_to_256(c));
  }
  return buf;
}

std::string sgr_bg(Rgb c) {
  if (no_color()) return {};
  char buf[32];
  if (color_level() >= 24) {
    std::snprintf(buf, sizeof(buf), "\x1b[48;2;%u;%u;%um", c.r, c.g, c.b);
  } else {
    std::snprintf(buf, sizeof(buf), "\x1b[48;5;%dm", rgb_to_256(c));
  }
  return buf;
}

std::string osc_cursor(Rgb c) {
  if (no_color()) return {};
  char buf[32];
  std::snprintf(buf, sizeof(buf), "\x1b]12;#%02x%02x%02x\x07", c.r, c.g, c.b);
  return buf;
}

std::string osc_cursor_reset() {
  if (no_color()) return {};
  return "\x1b]112\x07";
}

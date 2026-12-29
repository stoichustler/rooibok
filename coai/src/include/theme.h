#pragma once

#include <cstdint>
#include <string>

struct Rgb {
  uint8_t r, g, b;
};

struct Theme {
  Rgb bg_base;
  Rgb bg_light;
  Rgb bg_dark;
  Rgb bg_raised;
  Rgb bg_sel;
  Rgb accent;
  Rgb text_primary;
  Rgb text_secondary;
  Rgb gray_dim;
  Rgb error;
  Rgb success;
};

extern const Theme kTheme;

bool no_color();
int color_level();  // 24, 8, or 4 (bit depth of color)

std::string sgr_reset();
std::string sgr_fg(Rgb c);
std::string sgr_bg(Rgb c);

// OSC 12 set cursor / OSC 112 restore.
std::string osc_cursor(Rgb c);
std::string osc_cursor_reset();

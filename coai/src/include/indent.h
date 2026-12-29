#pragma once

#include <string>
#include <vector>

// Display tabstop, insert/outdent unit, and whether Tab inserts spaces.
struct IndentStyle {
  int tabstop = 8;
  int shiftwidth = 8;
  bool expand = false;
};

// Buffer contents first (Zed auto-detect). A modeline can override.
// EditorConfig only fills in when the file itself has no indent.
IndentStyle detect_indent(const std::string& path, const std::vector<std::string>& lines,
                          const std::string& ft);

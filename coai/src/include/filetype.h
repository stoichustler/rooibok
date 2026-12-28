#pragma once

#include <string>
#include <vector>

// Vim-like: name, then extension, then #! shebang.
std::string detect_filetype(const std::string& path, const std::vector<std::string>& lines);

#pragma once

#include <cstdarg>

void debug_init(bool on);
bool debug_on();
void debug_log(const char* fmt, ...);
void debug_install_crash();

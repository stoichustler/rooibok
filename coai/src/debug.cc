#include "debug.h"

#include "term.h"

#include <cstdarg>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>

namespace {
bool g_on = false;
int g_fd = -1;

void write_str(int fd, const char* s) {
  if (!s) return;
  size_t n = std::strlen(s);
  while (n) {
    ssize_t w = ::write(fd, s, n);
    if (w < 0) return;
    s += w;
    n -= static_cast<size_t>(w);
  }
}

const char* sig_name(int sig) {
  switch (sig) {
    case SIGABRT:
      return "SIGABRT (Abort)";
    case SIGSEGV:
      return "SIGSEGV";
    case SIGBUS:
      return "SIGBUS";
    case SIGILL:
      return "SIGILL";
    case SIGFPE:
      return "SIGFPE";
    case SIGTRAP:
      return "SIGTRAP";
    default:
      return "signal";
  }
}

void on_crash(int sig) {
  Term::emergency_leave();
  char head[128];
  int n = std::snprintf(head, sizeof(head), "\ncoai: abort: %s (%d)\n", sig_name(sig), sig);
  if (n > 0) {
    write_str(STDERR_FILENO, head);
    if (g_fd >= 0) write_str(g_fd, head);
  }
  void* frames[32];
  int nf = backtrace(frames, 32);
  write_str(STDERR_FILENO, "backtrace:\n");
  backtrace_symbols_fd(frames, nf, STDERR_FILENO);
  if (g_fd >= 0) {
    write_str(g_fd, "backtrace:\n");
    backtrace_symbols_fd(frames, nf, g_fd);
  }
  // reraise with default action
  struct sigaction sa {};
  sa.sa_handler = SIG_DFL;
  sigemptyset(&sa.sa_mask);
  sigaction(sig, &sa, nullptr);
  raise(sig);
}
}  // namespace

void debug_init(bool on) {
  g_on = on;
  if (!on) return;
  const char* path = std::getenv("COAI_DEBUG_LOG");
  if (!path || !path[0]) path = "coai.debug.log";
  g_fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
}

bool debug_on() { return g_on; }

void debug_log(const char* fmt, ...) {
  if (!g_on || g_fd < 0) return;
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (n <= 0) return;
  if (n > static_cast<int>(sizeof(buf) - 2)) n = static_cast<int>(sizeof(buf) - 2);
  buf[n] = '\n';
  if (::write(g_fd, buf, static_cast<size_t>(n + 1)) < 0) return;
}

void debug_install_crash() {
  struct sigaction sa {};
  sa.sa_handler = on_crash;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESETHAND;
  sigaction(SIGABRT, &sa, nullptr);
  sigaction(SIGSEGV, &sa, nullptr);
  sigaction(SIGBUS, &sa, nullptr);
  sigaction(SIGILL, &sa, nullptr);
  sigaction(SIGFPE, &sa, nullptr);
}

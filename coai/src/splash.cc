#include "splash.h"

#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace {

std::string cache_path() {
  const char* xdg = std::getenv("XDG_CACHE_HOME");
  std::string dir;
  if (xdg && xdg[0]) {
    dir = xdg;
  } else {
    const char* home = std::getenv("HOME");
    if (!home || !home[0]) return {};
    dir = std::string(home) + "/.cache";
  }
  dir += "/coai";
  return dir + "/splash-seen";
}

}  // namespace

bool splash_pending() {
  std::string p = cache_path();
  if (p.empty()) return true;
  return access(p.c_str(), F_OK) != 0;
}

void splash_mark_seen() {
  std::string p = cache_path();
  if (p.empty()) return;
  auto slash = p.rfind('/');
  if (slash == std::string::npos) return;
  std::string dir = p.substr(0, slash);
  mkdir(dir.c_str(), 0755);
  int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd >= 0) close(fd);
}

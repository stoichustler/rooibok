#pragma once

#include <string>
#include <sys/types.h>

struct GrokReq {
  int fd = -1;
  pid_t pid = -1;
  std::string path;
  std::string err;
};

bool grok_start(const std::string& user, const std::string& context, GrokReq* out);
std::string grok_delta(const std::string& chunk);

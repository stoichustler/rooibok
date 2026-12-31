#include "agent.h"
#include "grok.h"

#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

Agent::~Agent() { abort(); }

void Agent::scroll_by(int n, int view_h) {
  (void)view_h;
  scroll_ += n;
  if (scroll_ < 0) scroll_ = 0;
}

void Agent::abort() {
  if (fd_ >= 0) {
    close(fd_);
    fd_ = -1;
  }
  if (pid_ > 0) {
    kill(pid_, SIGTERM);
    int st = 0;
    waitpid(pid_, &st, 0);
    pid_ = -1;
  }
  if (!req_path_.empty()) {
    unlink(req_path_.c_str());
    req_path_.clear();
  }
}

void Agent::send(const std::string& user, const std::string& context) {
  if (user.empty() || busy()) return;
  err_.clear();
  acc_.clear();
  scroll_ = 0;
  AgentTurn u;
  u.user = true;
  u.text = user;
  turns_.push_back(u);
  AgentTurn a;
  a.user = false;
  turns_.push_back(a);

  GrokReq g;
  if (!grok_start(user, context, &g)) {
    err_ = g.err;
    turns_.back().text = err_;
    return;
  }
  int fl = fcntl(g.fd, F_GETFL, 0);
  if (fl >= 0) fcntl(g.fd, F_SETFL, fl | O_NONBLOCK);
  fd_ = g.fd;
  pid_ = g.pid;
  req_path_ = g.path;
}

void Agent::pump() {
  if (fd_ < 0) return;
  char buf[4096];
  for (;;) {
    ssize_t n = ::read(fd_, buf, sizeof(buf));
    if (n > 0) {
      acc_.append(buf, static_cast<size_t>(n));
      std::string d = grok_delta(std::string(buf, static_cast<size_t>(n)));
      if (!d.empty() && !turns_.empty() && !turns_.back().user) turns_.back().text += d;
      continue;
    }
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      int st = 0;
      if (pid_ > 0) waitpid(pid_, &st, 0);
      pid_ = -1;
      close(fd_);
      fd_ = -1;
      if (!req_path_.empty()) {
        unlink(req_path_.c_str());
        req_path_.clear();
      }
      if (!turns_.empty() && !turns_.back().user && turns_.back().text.empty()) {
        if (!acc_.empty()) turns_.back().text = acc_;
        else turns_.back().text = "(no reply)";
      }
      return;
    }
    break;
  }
}

#include "agent.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <signal.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace {

std::string json_escape(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') {
      o += '\\';
      o += static_cast<char>(c);
    } else if (c == '\n')
      o += "\\n";
    else if (c == '\r')
      o += "\\r";
    else if (c == '\t')
      o += "\\t";
    else if (c >= 32)
      o += static_cast<char>(c);
  }
  return o;
}

std::string extract_delta(const std::string& chunk) {
  std::string out;
  size_t i = 0;
  while (true) {
    size_t p = chunk.find("\"content\"", i);
    if (p == std::string::npos) break;
    p = chunk.find(':', p);
    if (p == std::string::npos) break;
    ++p;
    while (p < chunk.size() && (chunk[p] == ' ' || chunk[p] == '\t')) ++p;
    if (p >= chunk.size() || chunk[p] != '"') {
      i = p;
      continue;
    }
    ++p;
    while (p < chunk.size() && chunk[p] != '"') {
      if (chunk[p] == '\\' && p + 1 < chunk.size()) {
        char n = chunk[p + 1];
        if (n == 'n')
          out += '\n';
        else if (n == 't')
          out += '\t';
        else if (n == 'r')
          out += '\r';
        else
          out += n;
        p += 2;
        continue;
      }
      out += chunk[p];
      ++p;
    }
    i = p + 1;
  }
  return out;
}

std::string toml_quoted(const std::string& src, const char* key) {
  std::string pat = std::string(key) + " = \"";
  size_t p = src.find(pat);
  if (p == std::string::npos) {
    pat = std::string(key) + "=\"";
    p = src.find(pat);
  }
  if (p == std::string::npos) return {};
  p += pat.size();
  size_t e = src.find('"', p);
  if (e == std::string::npos) return {};
  return src.substr(p, e - p);
}

struct GrokCfg {
  std::string base;
  std::string key;
  std::string model;
};

GrokCfg grok_cfg() {
  GrokCfg c;
  c.base = "https://api.x.ai/v1";
  c.model = "grok-4.6";
  const char* home = std::getenv("HOME");
  if (home && home[0]) {
    std::ifstream in(std::string(home) + "/.grok/config.toml");
    if (in) {
      std::ostringstream ss;
      ss << in.rdbuf();
      std::string t = ss.str();
      std::string def = toml_quoted(t, "default");
      std::string url = toml_quoted(t, "base_url");
      std::string key = toml_quoted(t, "api_key");
      std::string model = toml_quoted(t, "model");
      if (!url.empty()) c.base = url;
      if (!key.empty()) c.key = key;
      if (!def.empty())
        c.model = def;
      else if (!model.empty())
        c.model = model;
    }
  }
  auto env = [](const char* k) {
    const char* v = std::getenv(k);
    return (v && v[0]) ? std::string(v) : std::string();
  };
  std::string b = env("COAI_BASE_URL");
  if (b.empty()) b = env("XAI_BASE_URL");
  if (!b.empty()) c.base = b;
  std::string k = env("COAI_API_KEY");
  if (k.empty()) k = env("XAI_API_KEY");
  if (!k.empty()) c.key = k;
  std::string m = env("COAI_MODEL");
  if (m.empty()) m = env("XAI_MODEL");
  if (!m.empty()) c.model = m;
  return c;
}

}  // namespace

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

  GrokCfg cfg = grok_cfg();
  if (cfg.base.empty()) {
    err_ = "set COAI_BASE_URL or XAI_API_KEY";
    turns_.back().text = err_;
    return;
  }
  if (cfg.key.empty()) {
    err_ = "set XAI_API_KEY (or COAI_API_KEY)";
    turns_.back().text = err_;
    return;
  }

  std::string url = cfg.base;
  if (url.back() == '/') url.pop_back();
  if (url.find("/chat/completions") == std::string::npos) url += "/chat/completions";

  std::string sys = context;
  std::string body = "{\"model\":\"";
  body += json_escape(cfg.model);
  body += "\",\"stream\":true,\"messages\":[";
  if (!sys.empty()) {
    body += "{\"role\":\"system\",\"content\":\"";
    body += json_escape(sys);
    body += "\"},";
  }
  body += "{\"role\":\"user\",\"content\":\"";
  body += json_escape(user);
  body += "\"}]}";

  char tmp[] = "/tmp/coaiXXXXXX";
  int tfd = mkstemp(tmp);
  if (tfd < 0) {
    err_ = "tmp failed";
    turns_.back().text = err_;
    return;
  }
  ssize_t wr = write(tfd, body.data(), body.size());
  (void)wr;
  close(tfd);

  int fds[2];
  if (pipe(fds) < 0) {
    unlink(tmp);
    err_ = "pipe failed";
    turns_.back().text = err_;
    return;
  }
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    unlink(tmp);
    err_ = "fork failed";
    turns_.back().text = err_;
    return;
  }
  if (pid == 0) {
    close(fds[0]);
    dup2(fds[1], 1);
    dup2(fds[1], 2);
    close(fds[1]);
    std::string dflag = std::string("@") + tmp;
    std::string auth = std::string("Authorization: Bearer ") + cfg.key;
    if (!auth.empty()) {
      execlp("curl", "curl", "-sS", "-N", "-X", "POST", url.c_str(), "-H",
             "Content-Type: application/json", "-H", auth.c_str(), "-d", dflag.c_str(),
             static_cast<char*>(nullptr));
    } else {
      execlp("curl", "curl", "-sS", "-N", "-X", "POST", url.c_str(), "-H",
             "Content-Type: application/json", "-d", dflag.c_str(), static_cast<char*>(nullptr));
    }
    _exit(127);
  }
  close(fds[1]);
  int fl = fcntl(fds[0], F_GETFL, 0);
  if (fl >= 0) fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
  fd_ = fds[0];
  pid_ = pid;
  req_path_ = tmp;
}

void Agent::pump() {
  if (fd_ < 0) return;
  char buf[4096];
  for (;;) {
    ssize_t n = ::read(fd_, buf, sizeof(buf));
    if (n > 0) {
      acc_.append(buf, static_cast<size_t>(n));
      std::string d = extract_delta(std::string(buf, static_cast<size_t>(n)));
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

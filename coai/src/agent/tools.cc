#include "agent/tools.h"

#include "agent/backend.h"

#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <signal.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr long kMaxRead = 256 * 1024;
constexpr size_t kMaxWrite = 1024 * 1024;

std::string trim(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
    s.pop_back();
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
  return s.substr(i);
}

bool skip_dir(const std::string& name) {
  return name == ".git" || name == ".hg" || name == ".svn" || name == "node_modules" ||
         name == "target" || name == "build" || name == "out" || name == "dist" ||
         name == "__pycache__" || name == ".cache" || name == ".grok" || name == ".agents";
}

bool split_path(const std::string& p, std::vector<std::string>* parts) {
  parts->clear();
  size_t i = 0;
  while (i < p.size()) {
    if (p[i] == '/') {
      ++i;
      continue;
    }
    size_t e = p.find('/', i);
    if (e == std::string::npos) e = p.size();
    std::string part = p.substr(i, e - i);
    if (part == ".") {
      i = e;
      continue;
    }
    if (part == "..") {
      if (parts->empty()) return false;
      parts->pop_back();
    } else {
      parts->push_back(part);
    }
    i = e;
  }
  return true;
}

bool resolve_under(const std::string& root, const std::string& in, std::string* out, std::string* err) {
  if (in.empty()) {
    *err = "empty path";
    return false;
  }
  const bool abs_root = !root.empty() && root != "." && root[0] == '/';
  if (in[0] == '/' && !abs_root) {
    *err = "path outside workspace";
    return false;
  }
  std::string cand = in;
  if (in[0] != '/') {
    cand = (root.empty() || root == ".") ? in : (root.back() == '/' ? root + in : root + "/" + in);
  }
  std::vector<std::string> rparts;
  std::vector<std::string> cparts;
  if (!split_path(abs_root ? root : std::string(), &rparts) || !split_path(cand, &cparts)) {
    *err = "path escapes workspace";
    return false;
  }
  if (cparts.size() < rparts.size()) {
    *err = "path escapes workspace";
    return false;
  }
  for (size_t i = 0; i < rparts.size(); ++i) {
    if (cparts[i] != rparts[i]) {
      *err = "path outside workspace";
      return false;
    }
  }
  if (cparts.empty()) {
    *out = abs_root ? root : std::string(".");
    return true;
  }
  *out = abs_root ? "/" : "";
  for (size_t i = 0; i < cparts.size(); ++i) {
    if (i || abs_root) {
      if (!out->empty() && out->back() != '/') *out += '/';
    }
    *out += cparts[i];
  }
  return true;
}

std::string kv(const std::string& body, const char* key) {
  std::string pat = std::string(key) + ":";
  size_t p = 0;
  while (p < body.size()) {
    size_t nl = body.find('\n', p);
    std::string line = body.substr(p, nl == std::string::npos ? nl : nl - p);
    if (line.size() >= pat.size() && line.compare(0, pat.size(), pat) == 0) {
      return trim(line.substr(pat.size()));
    }
    if (nl == std::string::npos) break;
    p = nl + 1;
  }
  return {};
}

std::string after_key(const std::string& body, const char* key) {
  std::string pat = std::string(key) + ":";
  size_t p = body.find(pat);
  if (p == std::string::npos) return {};
  p += pat.size();
  if (p < body.size() && (body[p] == ' ' || body[p] == '\t')) ++p;
  if (p < body.size() && body[p] == '\n') ++p;
  std::string s = body.substr(p);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s;
}

ToolCall parse_body(const std::string& name, const std::string& body) {
  ToolCall t;
  t.name = name;
  t.path = kv(body, "path");
  t.pattern = kv(body, "pattern");
  t.command = kv(body, "command");
  if (t.command.empty()) t.command = kv(body, "cmd");
  t.prompt = kv(body, "prompt");
  if (t.prompt.empty()) t.prompt = after_key(body, "prompt");
  t.glob = kv(body, "glob");
  t.id = kv(body, "id");
  t.status = kv(body, "status");
  std::string to = kv(body, "timeout");
  if (!to.empty()) t.timeout = std::atoi(to.c_str());
  std::string bg = kv(body, "background");
  t.background = bg == "true" || bg == "1";
  std::string all = kv(body, "replace_all");
  t.replace_all = all == "true" || all == "1";
  t.old_string = after_key(body, "old_string");
  if (t.old_string.empty()) t.old_string = kv(body, "old_string");
  t.new_string = after_key(body, "new_string");
  if (t.new_string.empty()) t.new_string = kv(body, "new_string");
  std::string off = kv(body, "offset");
  std::string lim = kv(body, "limit");
  if (!off.empty()) t.offset = std::atoi(off.c_str());
  if (!lim.empty()) t.limit = std::atoi(lim.c_str());
  if (body.find("content:") != std::string::npos) {
    t.has_content = true;
    t.content = after_key(body, "content");
  }
  return t;
}

bool mkdir_p(const std::string& dir) {
  if (dir.empty() || dir == "/") return true;
  struct stat st {};
  if (stat(dir.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
  size_t sl = dir.find_last_of('/');
  if (sl != std::string::npos && sl > 0) {
    if (!mkdir_p(dir.substr(0, sl))) return false;
  }
  return mkdir(dir.c_str(), 0755) == 0 || errno == EEXIST;
}

bool looks_binary(const std::string& s) {
  size_t n = s.size() < 4096 ? s.size() : 4096;
  int bad = 0;
  for (size_t i = 0; i < n; ++i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == 0) return true;
    if (c < 0x09 || (c > 0x0d && c < 0x20)) ++bad;
  }
  return n > 0 && bad * 20 > static_cast<int>(n);
}

std::string tool_read(const std::string& path, int offset, int limit) {
  struct stat st {};
  if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return "error: not a file";
  if (st.st_size > kMaxRead) return "error: file too large";
  std::ifstream in(path, std::ios::binary);
  if (!in) return "error: cannot read";
  std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (looks_binary(raw)) return "error: binary file";
  std::istringstream in2(raw);
  std::ostringstream ss;
  int line = 0;
  int shown = 0;
  int start = offset > 0 ? offset : 1;
  int maxn = limit > 0 ? limit : 80;
  std::string ln;
  while (std::getline(in2, ln)) {
    ++line;
    if (line < start) continue;
    if (shown >= maxn) {
      ss << "... truncated\n";
      break;
    }
    ss << line << '\t' << ln << '\n';
    ++shown;
  }
  if (!shown) return "(empty)";
  return ss.str();
}

std::string strip_fence(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
    s.pop_back();
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
  if (i) s = s.substr(i);
  if (s.compare(0, 3, "```") != 0) return s;
  size_t nl = s.find('\n');
  if (nl == std::string::npos) return s;
  s = s.substr(nl + 1);
  size_t end = s.rfind("```");
  if (end != std::string::npos) {
    size_t only = s.find_first_not_of(" \t\r\n", end + 3);
    if (only == std::string::npos) s.resize(end);
  }
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s;
}

std::string tool_write(const std::string& path, const std::string& content) {
  std::string body = strip_fence(content);
  if (body.size() > kMaxWrite) return "error: content too large";
  size_t sl = path.find_last_of('/');
  if (sl != std::string::npos && sl > 0) {
    if (!mkdir_p(path.substr(0, sl))) return "error: mkdir failed";
  }
  std::ofstream out(path, std::ios::binary);
  if (!out) return "error: cannot write";
  out.write(body.data(), static_cast<std::streamsize>(body.size()));
  if (!out) return "error: write failed";
  return "wrote " + path + " (" + std::to_string(body.size()) + " bytes)";
}

std::string tool_list(const std::string& path) {
  DIR* d = opendir(path.c_str());
  if (!d) return "error: cannot list";
  std::ostringstream ss;
  int n = 0;
  while (dirent* e = readdir(d)) {
    if (e->d_name[0] == '.' && (e->d_name[1] == 0 || (e->d_name[1] == '.' && e->d_name[2] == 0)))
      continue;
    std::string name = e->d_name;
    if (name[0] == '.' || skip_dir(name)) continue;
    std::string full = path;
    if (full.back() != '/') full += '/';
    full += name;
    struct stat st {};
    if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) name += '/';
    ss << name << '\n';
    if (++n >= 200) {
      ss << "... truncated\n";
      break;
    }
  }
  closedir(d);
  if (!n) return "(empty)";
  return ss.str();
}

std::string tool_mkdir(const std::string& path) {
  if (!mkdir_p(path)) return "error: mkdir failed";
  return "mkdir " + path;
}

bool glob_ok(const std::string& name, const std::string& glob) {
  if (glob.empty() || glob == "*") return true;
  if (glob.size() > 1 && glob[0] == '*' && glob[1] == '.') {
    std::string ext = glob.substr(1);
    return name.size() >= ext.size() && name.compare(name.size() - ext.size(), ext.size(), ext) == 0;
  }
  return name == glob;
}

void grep_walk(const std::string& dir, const std::string& pat, const std::string& glob, int* n,
               std::ostringstream* ss) {
  if (*n >= 80) return;
  DIR* d = opendir(dir.c_str());
  if (!d) return;
  while (dirent* e = readdir(d)) {
    if (e->d_name[0] == '.' && (e->d_name[1] == 0 || (e->d_name[1] == '.' && e->d_name[2] == 0)))
      continue;
    std::string name = e->d_name;
    if (name[0] == '.' || skip_dir(name)) continue;
    std::string full = dir;
    if (full.back() != '/') full += '/';
    full += name;
    struct stat st {};
    if (stat(full.c_str(), &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      grep_walk(full, pat, glob, n, ss);
      continue;
    }
    if (!S_ISREG(st.st_mode) || st.st_size > kMaxRead) continue;
    if (!glob_ok(name, glob)) continue;
    std::ifstream in(full, std::ios::binary);
    if (!in) continue;
    char probe[256];
    in.read(probe, sizeof(probe));
    std::string head(probe, static_cast<size_t>(in.gcount()));
    if (looks_binary(head)) continue;
    in.clear();
    in.seekg(0);
    std::string ln;
    int line = 0;
    while (std::getline(in, ln)) {
      ++line;
      if (ln.find(pat) == std::string::npos) continue;
      *ss << full << ':' << line << ':' << ln << '\n';
      if (++*n >= 80) {
        *ss << "... truncated\n";
        closedir(d);
        return;
      }
    }
  }
  closedir(d);
}

std::string tool_grep(const std::string& root, const std::string& pat, const std::string& glob) {
  if (pat.empty()) return "error: empty pattern";
  int fds[2];
  if (pipe(fds) == 0) {
    pid_t pid = fork();
    if (pid == 0) {
      close(fds[0]);
      dup2(fds[1], 1);
      dup2(fds[1], 2);
      close(fds[1]);
      if (chdir(root.c_str()) != 0) _exit(127);
      if (!glob.empty())
        execlp("rg", "rg", "-n", "-I", "--hidden", "-g", "!out", "-g", "!.git", "-g", glob.c_str(),
               "--", pat.c_str(), ".", static_cast<char*>(nullptr));
      else
        execlp("rg", "rg", "-n", "-I", "--hidden", "-g", "!out", "-g", "!.git", "--", pat.c_str(), ".",
               static_cast<char*>(nullptr));
      _exit(127);
    }
    if (pid > 0) {
      close(fds[1]);
      std::string o;
      char buf[4096];
      for (;;) {
        ssize_t n = ::read(fds[0], buf, sizeof(buf));
        if (n > 0) {
          o.append(buf, static_cast<size_t>(n));
          if (o.size() > 64 * 1024) {
            o += "\n... truncated";
            kill(pid, SIGKILL);
            break;
          }
          continue;
        }
        break;
      }
      close(fds[0]);
      int st = 0;
      waitpid(pid, &st, 0);
      if (WIFEXITED(st) && WEXITSTATUS(st) != 127) {
        if (o.empty()) return "(no matches)";
        return o;
      }
    } else {
      close(fds[0]);
      close(fds[1]);
    }
  }
  std::ostringstream ss;
  int n = 0;
  struct stat st {};
  if (stat(root.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
    if (!glob_ok(root, glob)) return "(no matches)";
    std::ifstream in(root, std::ios::binary);
    if (!in) return "error: cannot read";
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (looks_binary(raw)) return "(no matches)";
    std::istringstream in2(raw);
    std::string ln;
    int line = 0;
    while (std::getline(in2, ln)) {
      ++line;
      if (ln.find(pat) == std::string::npos) continue;
      ss << root << ':' << line << ':' << ln << '\n';
      if (++n >= 80) {
        ss << "... truncated\n";
        break;
      }
    }
  } else {
    grep_walk(root, pat, glob, &n, &ss);
  }
  if (!n) return "(no matches)";
  return ss.str();
}

std::string tool_str_replace(const std::string& path, const std::string& old_s, const std::string& new_s,
                             bool all) {
  if (old_s.empty()) return "error: empty old_string";
  struct stat st {};
  if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return "error: not a file";
  if (st.st_size > static_cast<off_t>(kMaxWrite)) return "error: file too large";
  std::ifstream in(path, std::ios::binary);
  if (!in) return "error: cannot read";
  std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  size_t p = raw.find(old_s);
  if (p == std::string::npos) return "error: old_string not found";
  int n = 0;
  if (all) {
    while (p != std::string::npos) {
      raw.replace(p, old_s.size(), new_s);
      ++n;
      p = raw.find(old_s, p + new_s.size());
    }
  } else {
    if (raw.find(old_s, p + old_s.size()) != std::string::npos)
      return "error: old_string is not unique; pass replace_all true";
    raw.replace(p, old_s.size(), new_s);
    n = 1;
  }
  std::ofstream out(path, std::ios::binary);
  if (!out) return "error: cannot write";
  out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
  if (!out) return "error: write failed";
  return "replaced " + std::to_string(n) + " in " + path;
}

bool shell_refused(const std::string& cmd) {
  return cmd.find("rm -rf /") != std::string::npos || cmd.find("sudo ") != std::string::npos ||
         cmd.find("mkfs") != std::string::npos || cmd.find(":(){") != std::string::npos;
}

struct Job {
  int id = 0;
  pid_t pid = -1;
  int fd = -1;
  std::string cmd;
  std::string out;
  bool done = false;
  bool bg = false;
  int wait_left = 0;
  int tick = 0;
  int rc = -1;
};

std::string format_obs(const std::string& body, int rc) {
  std::ostringstream ss;
  ss << "<returncode>" << rc << "</returncode>\n";
  const size_t cap = 10000;
  if (body.size() <= cap) {
    ss << "<output>\n" << body << "</output>";
    return ss.str();
  }
  ss << "<warning>output too long; showing head and tail</warning>\n";
  ss << "<output_head>\n" << body.substr(0, 5000) << "</output_head>\n";
  ss << "<elided>" << (body.size() - cap) << " chars</elided>\n";
  ss << "<output_tail>\n" << body.substr(body.size() - 5000) << "</output_tail>";
  return ss.str();
}

std::vector<Job> g_jobs;
int g_job_seq = 0;

struct Todo {
  std::string id;
  std::string content;
  std::string status;
};

std::vector<Todo> g_todos;

void job_drain(Job* j) {
  if (j->fd < 0) return;
  char buf[4096];
  for (;;) {
    ssize_t n = ::read(j->fd, buf, sizeof(buf));
    if (n > 0) {
      j->out.append(buf, static_cast<size_t>(n));
      if (j->out.size() > 64 * 1024) {
        j->out += "\n... truncated";
        break;
      }
      continue;
    }
    break;
  }
}

void job_reap(Job* j) {
  if (j->done || j->pid <= 0) return;
  if (++j->tick >= 10) {
    j->tick = 0;
    if (j->wait_left > 0) --j->wait_left;
  }
  int st = 0;
  pid_t w = waitpid(j->pid, &st, WNOHANG);
  job_drain(j);
  if (w == j->pid) {
    j->done = true;
    j->pid = -1;
    if (j->fd >= 0) {
      close(j->fd);
      j->fd = -1;
    }
    if (WIFEXITED(st))
      j->rc = WEXITSTATUS(st);
    else if (WIFSIGNALED(st))
      j->rc = 128 + WTERMSIG(st);
  }
}

std::string tool_shell(const std::string& cwd, const std::string& cmd, int timeout_s, bool bg) {
  if (cmd.empty()) return "error: empty command";
  if (shell_refused(cmd)) return "error: refused";
  int fds[2];
  if (pipe(fds) < 0) return "error: pipe failed";
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return "error: fork failed";
  }
  if (pid == 0) {
    close(fds[0]);
    dup2(fds[1], 1);
    dup2(fds[1], 2);
    close(fds[1]);
    if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(127);
    setenv("PAGER", "cat", 1);
    setenv("MANPAGER", "cat", 1);
    setenv("LESS", "-R", 1);
    execl("/bin/sh", "sh", "-c", cmd.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }
  close(fds[1]);
  int fl = fcntl(fds[0], F_GETFL, 0);
  if (fl >= 0) fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
  Job j;
  j.id = ++g_job_seq;
  j.pid = pid;
  j.fd = fds[0];
  j.cmd = cmd;
  j.bg = bg;
  j.wait_left = timeout_s > 0 ? timeout_s : (bg ? 600 : 120);
  g_jobs.push_back(std::move(j));
  return "job " + std::to_string(g_jobs.back().id) + (bg ? " started" : " running");
}

std::string tool_todo(const ToolCall& call) {
  if (!call.content.empty() && call.id.empty()) {
    g_todos.clear();
    size_t i = 0;
    int n = 0;
    while (i < call.content.size()) {
      size_t nl = call.content.find('\n', i);
      std::string line = call.content.substr(i, nl == std::string::npos ? nl : nl - i);
      line = trim(line);
      if (!line.empty() && line[0] == '-') line = trim(line.substr(1));
      if (!line.empty()) {
        Todo t;
        t.id = std::to_string(++n);
        t.content = line;
        t.status = "pending";
        g_todos.push_back(t);
      }
      if (nl == std::string::npos) break;
      i = nl + 1;
    }
  } else if (!call.id.empty()) {
    for (auto& t : g_todos) {
      if (t.id == call.id) {
        if (!call.content.empty()) t.content = call.content;
        if (!call.status.empty()) t.status = call.status;
        else t.status = "completed";
      }
    }
  }
  if (g_todos.empty()) return "(no todos)";
  std::ostringstream ss;
  for (const auto& t : g_todos) ss << t.id << ". [" << t.status << "] " << t.content << '\n';
  return ss.str();
}

}  // namespace

std::string norm_tool(const std::string& name) {
  if (name == "read_file" || name == "read") return "read";
  if (name == "write_file" || name == "write") return "write";
  if (name == "search_replace" || name == "str_replace" || name == "edit") return "str_replace";
  if (name == "list_dir" || name == "list") return "list";
  if (name == "run_terminal_command" || name == "bash" || name == "shell") return "shell";
  if (name == "grep" || name == "search") return "grep";
  if (name == "todo_write" || name == "todo") return "todo";
  if (name == "job_wait" || name == "wait") return "wait";
  if (name == "grok" || name == "ask_grok") return "grok";
  return name;
}

ToolCall tool_from_json(const std::string& name, const std::string& args) {
  ToolCall t;
  t.name = norm_tool(name);
  std::string a = last_json_object(args);
  if (a.empty()) a = "{}";
  json_string(a, "path", &t.path);
  json_string(a, "content", &t.content);
  if (!t.content.empty() || a.find("\"content\"") != std::string::npos) t.has_content = true;
  json_string(a, "old_string", &t.old_string);
  json_string(a, "new_string", &t.new_string);
  json_string(a, "pattern", &t.pattern);
  json_string(a, "command", &t.command);
  if (t.command.empty()) json_string(a, "cmd", &t.command);
  json_string(a, "prompt", &t.prompt);
  json_string(a, "glob", &t.glob);
  json_int(a, "offset", &t.offset);
  json_int(a, "limit", &t.limit);
  json_int(a, "timeout", &t.timeout);
  json_string(a, "id", &t.id);
  json_string(a, "status", &t.status);
  std::string bg, all;
  if (json_string(a, "background", &bg)) t.background = bg == "true" || bg == "1";
  if (json_string(a, "replace_all", &all)) t.replace_all = all == "true" || all == "1";
  if (a.find("\"background\":true") != std::string::npos ||
      a.find("\"background\": true") != std::string::npos)
    t.background = true;
  if (a.find("\"replace_all\":true") != std::string::npos ||
      a.find("\"replace_all\": true") != std::string::npos)
    t.replace_all = true;
  return t;
}

std::vector<ToolCall> parse_tool_calls(const std::string& text) {
  std::vector<ToolCall> out;
  size_t i = 0;
  while (true) {
    size_t p = text.find("<tool", i);
    if (p == std::string::npos) break;
    size_t gt = text.find('>', p);
    if (gt == std::string::npos) break;
    std::string open = text.substr(p, gt - p + 1);
    std::string name;
    size_t npos = open.find("name=\"");
    if (npos != std::string::npos) {
      npos += 6;
      size_t e = open.find('"', npos);
      if (e != std::string::npos) name = open.substr(npos, e - npos);
    }
    size_t close = text.find("</tool>", gt);
    if (close == std::string::npos) break;
    std::string body = text.substr(gt + 1, close - (gt + 1));
    if (!name.empty()) {
      ToolCall t = parse_body(norm_tool(name), body);
      t.name = norm_tool(name);
      out.push_back(t);
    }
    i = close + 7;
  }
  return out;
}

std::vector<ToolCall> parse_bash_fences(const std::string& text) {
  std::vector<ToolCall> out;
  auto fences = extract_fences(text);
  for (const auto& f : fences) {
    if (f.lang != "bash" && f.lang != "sh" && f.lang != "shell" && f.lang != "mswea_bash_command")
      continue;
    ToolCall t;
    t.name = "shell";
    t.command = f.body;
    if (!t.command.empty()) out.push_back(t);
  }
  return out;
}

bool tool_call_ok(const ToolCall& t) {
  std::string n = norm_tool(t.name);
  if (n == "shell") return !t.command.empty();
  if (n == "grok") return !t.prompt.empty();
  if (n == "read" || n == "write" || n == "str_replace" || n == "mkdir") return !t.path.empty();
  if (n == "grep") return !t.pattern.empty();
  if (n == "list" || n == "todo" || n == "wait" || n == "buffer") return true;
  return false;
}

std::vector<FenceFile> extract_fences(const std::string& text) {
  std::vector<FenceFile> out;
  size_t i = 0;
  while (i + 3 < text.size()) {
    size_t p = text.find("```", i);
    if (p == std::string::npos) break;
    size_t nl = text.find('\n', p + 3);
    if (nl == std::string::npos) break;
    std::string info = trim(text.substr(p + 3, nl - (p + 3)));
    size_t close = text.find("```", nl + 1);
    if (close == std::string::npos) break;
    FenceFile f;
    size_t sp = info.find_first_of(" \t:");
    if (sp == std::string::npos) {
      f.lang = info;
    } else {
      f.lang = info.substr(0, sp);
      f.path = trim(info.substr(sp + 1));
      if (!f.path.empty() && f.path[0] == ':') f.path = trim(f.path.substr(1));
    }
    for (char& c : f.lang) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    f.body = text.substr(nl + 1, close - (nl + 1));
    while (!f.body.empty() && (f.body.back() == '\n' || f.body.back() == '\r')) f.body.pop_back();
    if (!f.body.empty()) out.push_back(std::move(f));
    i = close + 3;
  }
  return out;
}

std::string path_from_text(const std::string& text) {
  const char* exts[] = {".html", ".htm", ".svg", ".py",  ".rs",  ".c",   ".h",   ".cc",  ".cpp",
                        ".hpp",  ".js",  ".ts",  ".css", ".json", ".xml", ".md",  ".sh",  ".go",
                        ".java", ".toml", ".yaml", ".yml", ".txt", ".vue", ".tsx", ".jsx", nullptr};
  size_t best = std::string::npos;
  size_t best_n = 0;
  for (int e = 0; exts[e]; ++e) {
    size_t n = std::strlen(exts[e]);
    size_t p = 0;
    while (true) {
      size_t at = text.find(exts[e], p);
      if (at == std::string::npos) break;
      size_t b = at;
      while (b > 0) {
        unsigned char c = static_cast<unsigned char>(text[b - 1]);
        if (!(std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == '/')) break;
        --b;
      }
      if (at > b) {
        best = b;
        best_n = at + n - b;
      }
      p = at + n;
    }
  }
  if (best == std::string::npos) return {};
  return text.substr(best, best_n);
}

std::string default_artifact(const std::string& lang, size_t i) {
  std::string base = "out";
  if (lang == "html" || lang == "htm")
    base = "index";
  else if (lang == "svg")
    base = "image";
  else if (lang == "python" || lang == "py")
    base = "main";
  else if (lang == "rust" || lang == "rs")
    base = "main";
  else if (lang == "c")
    base = "main";
  else if (lang == "cpp" || lang == "c++" || lang == "cc")
    base = "main";
  else if (lang == "javascript" || lang == "js")
    base = "main";
  else if (lang == "typescript" || lang == "ts")
    base = "main";
  else if (lang == "ppt" || lang == "pptx" || lang == "slides")
    base = "slides";
  if (i) base += std::to_string(i + 1);
  const char* ext = ".txt";
  if (lang == "html" || lang == "htm" || lang == "ppt" || lang == "pptx" || lang == "slides")
    ext = ".html";
  else if (lang == "svg")
    ext = ".svg";
  else if (lang == "python" || lang == "py")
    ext = ".py";
  else if (lang == "rust" || lang == "rs")
    ext = ".rs";
  else if (lang == "c")
    ext = ".c";
  else if (lang == "cpp" || lang == "c++" || lang == "cc")
    ext = ".cc";
  else if (lang == "h" || lang == "hpp")
    ext = ".h";
  else if (lang == "javascript" || lang == "js")
    ext = ".js";
  else if (lang == "typescript" || lang == "ts")
    ext = ".ts";
  else if (lang == "css")
    ext = ".css";
  else if (lang == "json")
    ext = ".json";
  else if (lang == "xml")
    ext = ".xml";
  else if (lang == "md" || lang == "markdown")
    ext = ".md";
  else if (lang == "sh" || lang == "bash")
    ext = ".sh";
  else if (lang == "go")
    ext = ".go";
  else if (lang == "java")
    ext = ".java";
  else if (lang == "toml")
    ext = ".toml";
  else if (lang == "yaml" || lang == "yml")
    ext = ".yaml";
  return draft_path(base + ext);
}

std::string draft_path(const std::string& path) {
  if (path.empty()) return ".ai-mini/out.txt";
  if (path[0] == '/') return path;
  if (path.compare(0, 9, ".ai-mini/") == 0 || path == ".ai-mini") return path;
  std::string p = path;
  while (p.compare(0, 2, "./") == 0) p = p.substr(2);
  if (p.compare(0, 9, ".ai-mini/") == 0) return p;
  return ".ai-mini/" + p;
}

std::string strip_tool_calls(const std::string& text) {
  std::string o;
  size_t i = 0;
  while (i < text.size()) {
    size_t p = text.find("<tool", i);
    if (p == std::string::npos) {
      o += text.substr(i);
      break;
    }
    o += text.substr(i, p - i);
    size_t close = text.find("</tool>", p);
    if (close == std::string::npos) {
      o += text.substr(p);
      break;
    }
    i = close + 7;
    if (i < text.size() && text[i] == '\n') ++i;
  }
  while (!o.empty() && (o.back() == ' ' || o.back() == '\n' || o.back() == '\t')) o.pop_back();
  return o;
}

std::string run_tool(const ToolCall& call, AgentHost* host) {
  if (!host) return "error: no host";
  std::string err;
  std::string name = norm_tool(call.name);
  if (name == "buffer") {
    if (!call.has_content) return host->buf_text();
    if (!host->set_buf_text(strip_fence(call.content), &err))
      return err.empty() ? "error: buffer" : err;
    return "updated buffer";
  }
  if (name == "todo") return tool_todo(call);
  if (name == "wait") {
    int id = call.offset ? call.offset : std::atoi(call.id.c_str());
    for (auto& j : g_jobs) {
      if (j.id != id) continue;
      job_reap(&j);
      if (!j.done) return "job " + std::to_string(id) + " running\n" + j.out;
      std::string o = j.out;
      return o.empty() ? std::string("(ok)") : o;
    }
    return "error: no job " + std::to_string(id);
  }
  if (name == "shell")
    return tool_shell(host->workspace(), call.command, call.timeout, call.background);
  if (name == "grok") return grok_ask(call.prompt);
  std::string path = call.path;
  if ((name == "list" || name == "grep") && path.empty()) path = ".";
  if (name != "list" && name != "grep" && path.empty()) return "error: missing path";
  std::string abs;
  if (!resolve_under(host->workspace(), path, &abs, &err)) return "error: " + err;
  if (name == "read") return tool_read(abs, call.offset, call.limit);
  if (name == "write") {
    struct stat st {};
    if (stat(abs.c_str(), &st) != 0) {
      path = draft_path(call.path);
      if (!resolve_under(host->workspace(), path, &abs, &err)) return "error: " + err;
    }
    std::string r = tool_write(abs, call.content);
    if (r.compare(0, 6, "error:") != 0) host->file_written(abs);
    return r;
  }
  if (name == "str_replace") {
    std::string r = tool_str_replace(abs, call.old_string, call.new_string, call.replace_all);
    if (r.compare(0, 6, "error:") != 0) host->file_written(abs);
    return r;
  }
  if (name == "list") return tool_list(abs);
  if (name == "mkdir") return tool_mkdir(abs);
  if (name == "grep") return tool_grep(abs, call.pattern, call.glob);
  return "error: unknown tool " + call.name;
}

std::string tool_todo_text() {
  if (g_todos.empty()) return {};
  std::ostringstream ss;
  for (const auto& t : g_todos) ss << t.id << ". [" << t.status << "] " << t.content << '\n';
  return ss.str();
}

bool tool_jobs_busy() {
  for (auto& j : g_jobs) {
    job_reap(&j);
    if (!j.done) return true;
  }
  return false;
}

void tool_jobs_pump() {
  for (auto& j : g_jobs) job_reap(&j);
}

void tool_jobs_abort() {
  for (auto& j : g_jobs) {
    if (j.pid > 0) {
      kill(j.pid, SIGTERM);
      int st = 0;
      waitpid(j.pid, &st, 0);
    }
    if (j.fd >= 0) close(j.fd);
  }
  g_jobs.clear();
}

bool tool_job_done(int id, std::string* out) {
  for (size_t i = 0; i < g_jobs.size(); ++i) {
    Job& j = g_jobs[i];
    if (j.id != id) continue;
    job_reap(&j);
    if (!j.done) {
      if (j.wait_left <= 0 && j.pid > 0) {
        kill(j.pid, SIGKILL);
        int st = 0;
        waitpid(j.pid, &st, 0);
        j.done = true;
        j.pid = -1;
        if (j.fd >= 0) {
          job_drain(&j);
          close(j.fd);
          j.fd = -1;
        }
        j.rc = 124;
        j.out += "\nerror: timeout";
      } else {
        return false;
      }
    }
    if (out) *out = format_obs(j.out, j.rc);
    g_jobs.erase(g_jobs.begin() + static_cast<std::ptrdiff_t>(i));
    return true;
  }
  if (out) *out = "error: no job";
  return true;
}

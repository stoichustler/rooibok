#include "agent/agent.h"
#include "agent/backend.h"
#include "agent/tools.h"

#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <signal.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace {

constexpr int kMaxRounds = 80;
constexpr int kMaxFormatErrors = 3;
constexpr size_t kMaxMsgs = 36;

std::string env_or(const char* k) {
  const char* v = std::getenv(k);
  return (v && v[0]) ? std::string(v) : std::string();
}

std::string load_rules(const std::string& root) {
  const char* names[] = {"AGENTS.md", "Agents.md", "CLAUDE.md", "Claude.md", nullptr};
  for (int i = 0; names[i]; ++i) {
    std::string p = root;
    if (!p.empty() && p.back() != '/') p += '/';
    p += names[i];
    std::ifstream in(p);
    if (!in) continue;
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string t = ss.str();
    size_t cap = ctx_limit() * 2;
    if (t.size() > cap) t.resize(cap);
    return t;
  }
  return {};
}

std::string sys_prompt(AgentHost* host) {
  std::string s =
      "You are CoAI, a coding agent in a terminal editor.\n"
      "Loop: reason, then act, then read the observation.\n"
      "Need the computer: call a tool. Prefer shell to inspect and run. Use "
      "read / write / str_replace / grep for files under the workspace.\n"
      "Each shell is a new subshell. cd and env do not persist; prefix the command.\n"
      "Never call shell with an empty command. Example: {\"command\": \"ip -4 addr\"}.\n"
      "A ```bash fence is also a shell action.\n"
      "If you already know the answer, reply in text with no tool call.\n"
      "After code changes, run the project's check (make, tests) via shell and fix "
      "until it passes. Write new files with write, not only in the chat.\n"
      "New generated files go under .ai-mini/ in the current directory "
      "(example: .ai-mini/index.html). Do not write new drafts into the repo root. "
      "Edits to files that already exist stay on those paths.\n";
  if (grok_configured()) {
    s += "Cloud Grok is available via the grok tool. Use it when this local model cannot do "
         "the task: too hard, too long for this context, needs current web knowledge, or the "
         "user asked for Grok. Pass the full question and any needed excerpts. Then apply the "
         "reply with local tools.\n";
  }
  if (host) {
    s += "Workspace: ";
    s += host->workspace();
    s += "\n";
    if (!host->buf_path().empty()) {
      s += "Open file: ";
      s += host->buf_path();
      s += "\n";
    }
    std::string rules = host->project_rules();
    if (rules.empty()) rules = load_rules(host->workspace());
    if (!rules.empty()) {
      s += "Project rules:\n";
      s += rules;
      s += "\n";
    }
  }
  return s;
}

std::string format_error_text(const std::string& err) {
  return std::string(
             "Tool call error:\n\n<error>\n") +
         err +
         "\n</error>\n\n"
         "Call a tool with arguments. For shell:\n"
         "- Tool: shell\n"
         "- Arguments: {\"command\": \"your_command_here\"}\n"
         "You can also put the command in a ```bash fence.\n"
         "If you can answer without the computer, reply in text with no tool call.\n";
}

std::vector<AgentToolCall> xml_to_calls(const std::vector<ToolCall>& xml) {
  std::vector<AgentToolCall> fake;
  for (size_t i = 0; i < xml.size(); ++i) {
    AgentToolCall c;
    c.id = "call_" + std::to_string(i);
    c.name = xml[i].name;
    c.args = "{\"path\":\"" + json_escape(xml[i].path) + "\"";
    if (xml[i].has_content) c.args += ",\"content\":\"" + json_escape(xml[i].content) + "\"";
    if (!xml[i].old_string.empty())
      c.args += ",\"old_string\":\"" + json_escape(xml[i].old_string) + "\"";
    if (!xml[i].new_string.empty())
      c.args += ",\"new_string\":\"" + json_escape(xml[i].new_string) + "\"";
    if (!xml[i].pattern.empty()) c.args += ",\"pattern\":\"" + json_escape(xml[i].pattern) + "\"";
    if (!xml[i].command.empty()) c.args += ",\"command\":\"" + json_escape(xml[i].command) + "\"";
    if (!xml[i].prompt.empty()) c.args += ",\"prompt\":\"" + json_escape(xml[i].prompt) + "\"";
    if (!xml[i].glob.empty()) c.args += ",\"glob\":\"" + json_escape(xml[i].glob) + "\"";
    if (!xml[i].id.empty()) c.args += ",\"id\":\"" + json_escape(xml[i].id) + "\"";
    if (!xml[i].status.empty()) c.args += ",\"status\":\"" + json_escape(xml[i].status) + "\"";
    if (xml[i].offset) c.args += ",\"offset\":" + std::to_string(xml[i].offset);
    if (xml[i].limit) c.args += ",\"limit\":" + std::to_string(xml[i].limit);
    if (xml[i].timeout) c.args += ",\"timeout\":" + std::to_string(xml[i].timeout);
    if (xml[i].background) c.args += ",\"background\":true";
    if (xml[i].replace_all) c.args += ",\"replace_all\":true";
    c.args += "}";
    fake.push_back(c);
  }
  return fake;
}

std::string calls_bad(const std::vector<AgentToolCall>& calls) {
  for (const auto& c : calls) {
    ToolCall t = tool_from_json(c.name, c.args);
    if (tool_call_ok(t)) continue;
    if (t.name == "shell") return "empty command. Call shell with {\"command\": \"...\"}.";
    if (t.name == "grok") return "empty prompt. Call grok with {\"prompt\": \"...\"}.";
    return "missing arguments for " + (t.name.empty() ? c.name : t.name);
  }
  return {};
}

std::string summarize_msg(const AgentMsg& m) {
  if (m.role == "tool") {
    std::string t = m.content;
    if (t.size() > 240) t.resize(240);
    for (char& c : t)
      if (c == '\n') c = ' ';
    return std::string("tool: ") + t;
  }
  if (!m.tool_calls.empty()) {
    std::string t = "called";
    for (const auto& c : m.tool_calls) {
      t += " ";
      t += c.name;
    }
    return t;
  }
  std::string t = m.content;
  if (t.size() > 400) t.resize(400);
  for (char& c : t)
    if (c == '\n') c = ' ';
  return t;
}

}  // namespace

bool Agent::busy() const { return pid_ > 0 || follow_ || wait_job_ > 0; }

void Agent::set_draft_col(size_t n) {
  if (n > draft_.size()) n = draft_.size();
  draft_col_ = n;
}

size_t Agent::tokens() const {
  size_t n = request_tokens(msgs_);
  if (!stream_text_.empty()) n += tokens_of(stream_text_);
  return n;
}

void Agent::maybe_compact() {
  if (msgs_.empty()) return;
  size_t keep_tail = 8;
  if (msgs_.size() <= kMaxMsgs && request_tokens(msgs_) + static_cast<size_t>(max_tokens()) + 64 <
                                      static_cast<size_t>(ctx_limit()))
    return;
  if (keep_tail + 2 > msgs_.size()) {
    fit_context();
    return;
  }
  std::string sum = "Earlier in this task:\n";
  size_t end = msgs_.size() - keep_tail;
  for (size_t i = 1; i < end; ++i) {
    sum += "- ";
    sum += summarize_msg(msgs_[i]);
    sum += "\n";
    if (sum.size() > 4000) break;
  }
  std::string todos = tool_todo_text();
  if (!todos.empty()) {
    sum += "Todos:\n";
    sum += todos;
  }
  std::vector<AgentMsg> o;
  o.push_back(msgs_[0]);
  AgentMsg mid;
  mid.role = "user";
  mid.content = sum;
  o.push_back(mid);
  o.insert(o.end(), msgs_.end() - static_cast<std::ptrdiff_t>(keep_tail), msgs_.end());
  msgs_ = std::move(o);
  fit_context();
}

void Agent::fit_context() {
  if (msgs_.empty()) return;
  auto trim_one = [](AgentMsg* m, size_t cap) {
    if (m->content.size() > cap) {
      m->content.resize(cap);
      m->content += "\n... truncated";
    }
    for (auto& c : m->tool_calls) {
      if (c.args.size() > cap) {
        c.args = last_json_object(c.args);
        if (c.args.size() > cap) c.args.resize(cap);
      }
    }
  };
  size_t budget = static_cast<size_t>(ctx_limit());
  size_t room = static_cast<size_t>(max_tokens()) + 128;
  if (budget > room) budget -= room;
  else budget = budget / 2;
  for (int pass = 0; pass < 8; ++pass) {
    if (request_tokens(msgs_) <= budget) return;
    size_t cap = 1200;
    if (pass >= 2) cap = 400;
    if (pass >= 4) cap = 160;
    for (size_t i = 1; i + 1 < msgs_.size(); ++i) trim_one(&msgs_[i], cap);
    if (request_tokens(msgs_) <= budget) return;
    if (msgs_.size() > 4) {
      msgs_.erase(msgs_.begin() + 2);
    }
  }
  if (msgs_.size() > 3) {
    AgentMsg keep0 = msgs_[0];
    AgentMsg keep1 = msgs_[1];
    AgentMsg last = msgs_.back();
    msgs_.clear();
    msgs_.push_back(keep0);
    msgs_.push_back(keep1);
    msgs_.push_back(last);
  }
  trim_one(&msgs_[0], 2000);
  if (msgs_.size() > 1) trim_one(&msgs_.back(), 800);
}

Agent::~Agent() { abort(); }

void Agent::scroll_by(int n, int view_h) {
  (void)view_h;
  scroll_ += n;
  if (scroll_ < 0) scroll_ = 0;
}

void Agent::abort() {
  follow_ = false;
  rounds_ = 0;
  format_errors_ = 0;
  host_ = nullptr;
  wait_job_ = 0;
  stream_text_.clear();
  stream_tools_.clear();
  tool_jobs_abort();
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

bool Agent::start_http() {
  maybe_compact();
  AgentReq g;
  std::string backend = env_or("COAI_BACKEND");
  const bool grok = backend == "grok";
  if (!(grok ? grok_start(msgs_, &g) : qwen_start(msgs_, &g))) {
    err_ = g.err;
    if (!turns_.empty() && turns_.back().kind != AgentTurn::User) turns_.back().text = err_;
    follow_ = false;
    return false;
  }
  int fl = fcntl(g.fd, F_GETFL, 0);
  if (fl >= 0) fcntl(g.fd, F_SETFL, fl | O_NONBLOCK);
  fd_ = g.fd;
  pid_ = g.pid;
  req_path_ = g.path;
  acc_.clear();
  sse_i_ = 0;
  stream_text_.clear();
  stream_tools_.clear();
  follow_ = false;
  return true;
}

void Agent::send(const std::string& user, const std::string& context, AgentHost* host) {
  if (user.empty() || busy()) return;
  err_.clear();
  acc_.clear();
  sse_i_ = 0;
  draft_col_ = 0;
  host_ = host;
  rounds_ = 0;
  format_errors_ = 0;
  follow_ = false;
  stream_text_.clear();
  stream_tools_.clear();

  AgentTurn u;
  u.kind = AgentTurn::User;
  u.text = user;
  turns_.push_back(u);
  AgentTurn a;
  a.kind = AgentTurn::Assistant;
  turns_.push_back(a);

  if (msgs_.empty()) {
    AgentMsg sys;
    sys.role = "system";
    sys.content = sys_prompt(host);
    msgs_.push_back(sys);
  }
  AgentMsg um;
  um.role = "user";
  um.content = user;
  if (!context.empty()) {
    std::string ctx = context;
    size_t cap = static_cast<size_t>(ctx_limit());
    if (cap > 1500) cap = 1500;
    if (ctx.size() > cap) ctx.resize(cap);
    um.content += "\n\n[context]\n";
    um.content += ctx;
  }
  msgs_.push_back(um);
  maybe_compact();
  start_http();
}

void Agent::retry_format(const std::string& shown, const std::string& err) {
  if (!turns_.empty() && turns_.back().kind == AgentTurn::Assistant) {
    if (shown.empty())
      turns_.pop_back();
    else
      turns_.back().text = shown;
  }
  AgentMsg asst;
  asst.role = "assistant";
  asst.content = shown;
  msgs_.push_back(asst);
  AgentMsg um;
  um.role = "user";
  um.content = format_error_text(err);
  msgs_.push_back(um);
  if (++format_errors_ >= kMaxFormatErrors || rounds_ >= kMaxRounds) {
    follow_ = false;
    AgentTurn lim;
    lim.kind = AgentTurn::Assistant;
    lim.text = format_errors_ >= kMaxFormatErrors ? "(format error)" : "(tool limit)";
    turns_.push_back(lim);
    return;
  }
  ++rounds_;
  follow_ = true;
  AgentTurn next;
  next.kind = AgentTurn::Assistant;
  turns_.push_back(next);
  start_http();
}

void Agent::apply_calls(const std::vector<AgentToolCall>& calls, const std::string& shown) {
  format_errors_ = 0;
  if (!turns_.empty() && turns_.back().kind == AgentTurn::Assistant) {
    if (shown.empty())
      turns_.pop_back();
    else
      turns_.back().text = shown;
  }

  AgentMsg asst;
  asst.role = "assistant";
  asst.content = shown;
  asst.tool_calls = calls;
  msgs_.push_back(asst);

  int pending_wait = 0;
  for (size_t i = 0; i < calls.size(); ++i) {
    AgentToolCall c = calls[i];
    c.args = last_json_object(c.args);
    if (c.args.empty()) c.args = "{}";
    asst.tool_calls[i] = c;
    ToolCall t = tool_from_json(c.name, c.args);
    AgentTurn vis;
    vis.kind = AgentTurn::Tool;
    vis.tool = t.name;
    if (t.name == "grep")
      vis.path = t.pattern;
    else if (t.name == "shell" || t.name == "wait")
      vis.path = t.command.empty() ? t.id : t.command;
    else if (t.name == "grok")
      vis.path = t.prompt;
    else
      vis.path = t.path;
    vis.text = run_tool(t, host_);
    vis.ok = vis.text.compare(0, 6, "error:") != 0;
    turns_.push_back(vis);

    if (t.name == "shell" && !t.background && vis.text.compare(0, 4, "job ") == 0)
      pending_wait = std::atoi(vis.text.c_str() + 4);

    AgentMsg tm;
    tm.role = "tool";
    tm.tool_id = c.id.empty() ? ("call_" + std::to_string(i)) : c.id;
    tm.content = vis.text;
    if (tm.content.size() > 4000) {
      tm.content.resize(4000);
      tm.content += "\n... truncated";
    }
    msgs_.push_back(tm);
  }
  maybe_compact();
  if (pending_wait > 0) {
    wait_job_ = pending_wait;
    follow_ = true;
    return;
  }

  if (rounds_ >= kMaxRounds) {
    follow_ = false;
    AgentTurn lim;
    lim.kind = AgentTurn::Assistant;
    lim.text = "(tool limit)";
    turns_.push_back(lim);
    return;
  }
  ++rounds_;
  follow_ = true;
  AgentTurn next;
  next.kind = AgentTurn::Assistant;
  turns_.push_back(next);
  start_http();
}

bool Agent::save_fences(const std::string& text) {
  if (!host_) return false;
  auto fences = extract_fences(text);
  if (fences.empty()) return false;
  std::string hinted = path_from_text(text);
  bool did = false;
  for (size_t i = 0; i < fences.size(); ++i) {
    std::string path = fences[i].path;
    if (path.empty() && i == 0) path = hinted;
    if (path.empty()) path = default_artifact(fences[i].lang, i);
    ToolCall t;
    t.name = "write";
    t.path = path;
    t.content = fences[i].body;
    t.has_content = true;
    AgentTurn vis;
    vis.kind = AgentTurn::Tool;
    vis.tool = "write";
    vis.path = path;
    vis.text = run_tool(t, host_);
    vis.ok = vis.text.compare(0, 6, "error:") != 0;
    turns_.push_back(vis);
    did = true;
  }
  return did;
}

void Agent::finish_stream() {
  int st = 0;
  if (pid_ > 0) waitpid(pid_, &st, 0);
  pid_ = -1;
  if (fd_ >= 0) {
    close(fd_);
    fd_ = -1;
  }
  if (!req_path_.empty()) {
    unlink(req_path_.c_str());
    req_path_.clear();
  }

  if (sse_i_ < acc_.size()) sse_apply(acc_.substr(sse_i_), &stream_text_, &stream_tools_);
  if (!turns_.empty() && turns_.back().kind == AgentTurn::Assistant &&
      turns_.back().text.empty() && !stream_text_.empty()) {
    turns_.back().text = stream_text_;
  }

  std::vector<AgentToolCall> native;
  for (const auto& c : stream_tools_) {
    if (!c.name.empty()) native.push_back(c);
  }
  std::string shown = strip_tool_calls(stream_text_);
  if (!native.empty()) {
    std::string bad = calls_bad(native);
    if (!bad.empty()) {
      retry_format(shown, bad);
      return;
    }
    apply_calls(native, shown);
    return;
  }
  auto xml = parse_tool_calls(stream_text_);
  if (!xml.empty()) {
    auto fake = xml_to_calls(xml);
    std::string bad = calls_bad(fake);
    if (!bad.empty()) {
      retry_format(shown, bad);
      return;
    }
    apply_calls(fake, shown);
    return;
  }
  auto bash = parse_bash_fences(stream_text_);
  if (!bash.empty()) {
    apply_calls(xml_to_calls(bash), shown);
    return;
  }

  std::string raw = stream_text_;
  if (raw.empty() && !turns_.empty() && turns_.back().kind == AgentTurn::Assistant)
    raw = turns_.back().text;
  if (raw.empty()) {
    retry_format({}, "empty response. Call a tool or reply in text.");
    return;
  }
  AgentMsg asst;
  asst.role = "assistant";
  asst.content = raw;
  msgs_.push_back(asst);
  maybe_compact();
  bool wrote = false;
  for (const auto& t : turns_) {
    if (t.kind == AgentTurn::Tool && t.tool == "write" && t.ok) wrote = true;
  }
  if (!wrote) save_fences(raw);
  follow_ = false;
}

void Agent::pump() {
  tool_jobs_pump();
  if (wait_job_ > 0) {
    std::string out;
    if (tool_job_done(wait_job_, &out)) {
      wait_job_ = 0;
      if (!turns_.empty() && turns_.back().kind == AgentTurn::Tool) turns_.back().text = out;
      if (!msgs_.empty() && msgs_.back().role == "tool") msgs_.back().content = out;
      if (rounds_ < kMaxRounds) {
        ++rounds_;
        follow_ = true;
        AgentTurn next;
        next.kind = AgentTurn::Assistant;
        turns_.push_back(next);
        start_http();
      } else {
        follow_ = false;
      }
    }
    return;
  }
  if (fd_ < 0) return;
  char buf[4096];
  for (;;) {
    ssize_t n = ::read(fd_, buf, sizeof(buf));
    if (n > 0) {
      acc_.append(buf, static_cast<size_t>(n));
      while (sse_i_ < acc_.size()) {
        size_t nl = acc_.find('\n', sse_i_);
        if (nl == std::string::npos) break;
        std::string line = acc_.substr(sse_i_, nl - sse_i_);
        sse_i_ = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 6, "data: ") == 0) line = line.substr(6);
        else if (line.compare(0, 5, "data:") == 0) line = line.substr(5);
        size_t before = stream_text_.size();
        sse_apply(line, &stream_text_, &stream_tools_);
        if (stream_text_.size() > before && !turns_.empty() &&
            turns_.back().kind == AgentTurn::Assistant) {
          turns_.back().text += stream_text_.substr(before);
        }
      }
      continue;
    }
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      finish_stream();
      return;
    }
    break;
  }
}

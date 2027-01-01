#pragma once

#include <string>
#include <sys/types.h>
#include <vector>

struct AgentTurn {
  enum Kind { User, Assistant, Tool };
  Kind kind = Assistant;
  std::string text;
  std::string tool;
  std::string path;
  bool ok = true;
};

struct AgentToolCall {
  std::string id;
  std::string name;
  std::string args;
};

struct AgentMsg {
  std::string role;
  std::string content;
  std::vector<AgentToolCall> tool_calls;
  std::string tool_id;
};

class AgentHost {
 public:
  virtual ~AgentHost() = default;
  virtual std::string workspace() const = 0;
  virtual std::string buf_path() const = 0;
  virtual std::string buf_text() const = 0;
  virtual std::string project_rules() const { return {}; }
  virtual bool set_buf_text(const std::string& text, std::string* err) = 0;
  virtual void file_written(const std::string& path) { (void)path; }
};

class Agent {
 public:
  ~Agent();

  bool busy() const;
  const std::vector<AgentTurn>& turns() const { return turns_; }
  std::string& draft() { return draft_; }
  const std::string& draft() const { return draft_; }
  size_t draft_col() const { return draft_col_; }
  void set_draft_col(size_t n);
  const std::string& error() const { return err_; }
  int scroll() const { return scroll_; }
  void set_scroll(int n) { scroll_ = n < 0 ? 0 : n; }
  void scroll_by(int n, int view_h);
  size_t tokens() const;

  void send(const std::string& user, const std::string& context, AgentHost* host);
  void pump();
  void abort();

 private:
  bool start_http();
  void finish_stream();
  void apply_calls(const std::vector<AgentToolCall>& calls, const std::string& shown);
  void retry_format(const std::string& shown, const std::string& err);
  bool save_fences(const std::string& text);
  void maybe_compact();
  void fit_context();

  std::vector<AgentTurn> turns_;
  std::vector<AgentMsg> msgs_;
  std::string draft_;
  size_t draft_col_ = 0;
  std::string err_;
  std::string acc_;
  std::string stream_text_;
  std::vector<AgentToolCall> stream_tools_;
  size_t sse_i_ = 0;
  int scroll_ = 0;
  int fd_ = -1;
  pid_t pid_ = -1;
  std::string req_path_;
  AgentHost* host_ = nullptr;
  int rounds_ = 0;
  int format_errors_ = 0;
  bool follow_ = false;
  int wait_job_ = 0;
};

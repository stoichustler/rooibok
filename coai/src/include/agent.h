#pragma once

#include <string>
#include <sys/types.h>
#include <vector>

struct AgentTurn {
  bool user = false;
  std::string text;
};

class Agent {
 public:
  ~Agent();

  bool busy() const { return pid_ > 0; }
  const std::vector<AgentTurn>& turns() const { return turns_; }
  std::string& draft() { return draft_; }
  const std::string& draft() const { return draft_; }
  const std::string& error() const { return err_; }
  int scroll() const { return scroll_; }
  void scroll_by(int n, int view_h);

  void send(const std::string& user, const std::string& context);
  void pump();
  void abort();

 private:
  std::vector<AgentTurn> turns_;
  std::string draft_;
  std::string err_;
  std::string acc_;
  int scroll_ = 0;
  int fd_ = -1;
  pid_t pid_ = -1;
  std::string req_path_;
};

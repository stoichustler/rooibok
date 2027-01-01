#pragma once

#include "agent/agent.h"

#include <string>
#include <vector>

struct ToolCall {
  std::string name;
  std::string path;
  std::string content;
  std::string old_string;
  std::string new_string;
  std::string pattern;
  std::string command;
  std::string prompt;
  std::string glob;
  std::string id;
  std::string status;
  int offset = 0;
  int limit = 0;
  int timeout = 0;
  bool has_content = false;
  bool replace_all = false;
  bool background = false;
};

struct FenceFile {
  std::string lang;
  std::string path;
  std::string body;
};

std::string norm_tool(const std::string& name);
ToolCall tool_from_json(const std::string& name, const std::string& args);
std::vector<ToolCall> parse_tool_calls(const std::string& text);
std::vector<ToolCall> parse_bash_fences(const std::string& text);
std::string strip_tool_calls(const std::string& text);
std::vector<FenceFile> extract_fences(const std::string& text);
bool tool_call_ok(const ToolCall& t);
std::string path_from_text(const std::string& text);
std::string default_artifact(const std::string& lang, size_t i);
std::string draft_path(const std::string& path);
std::string run_tool(const ToolCall& call, AgentHost* host);
std::string tool_todo_text();
bool tool_jobs_busy();
void tool_jobs_pump();
void tool_jobs_abort();
bool tool_job_done(int id, std::string* out);

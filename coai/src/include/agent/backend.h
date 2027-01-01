#pragma once

#include "agent/agent.h"

#include <string>
#include <sys/types.h>
#include <vector>

struct AgentReq {
  int fd = -1;
  pid_t pid = -1;
  std::string path;
  std::string err;
};

std::string json_escape(const std::string& s);
std::string json_unescape(const std::string& s);
bool json_string(const std::string& src, const char* key, std::string* out);
bool json_int(const std::string& src, const char* key, int* out);
std::string coalesce_tool_args(const std::string& prev, const std::string& chunk);
std::string last_json_object(const std::string& s);
std::string messages_json(const std::vector<AgentMsg>& msgs);
std::string tools_schema();
int ctx_limit();
int max_tokens();
size_t tokens_of(const std::string& s);
size_t request_tokens(const std::vector<AgentMsg>& msgs);
void sse_apply(const std::string& line, std::string* content, std::vector<AgentToolCall>* tools);

bool http_post(const std::string& url, const std::string& key, const std::string& body, AgentReq* out);
bool grok_start(const std::vector<AgentMsg>& msgs, AgentReq* out);
bool qwen_start(const std::vector<AgentMsg>& msgs, AgentReq* out);
bool grok_configured();
std::string grok_ask(const std::string& prompt);

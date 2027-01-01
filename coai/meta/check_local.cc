// shortcut: compile with `g++ -std=c++17 -Isrc/include src/agent/backend.cc src/agent/tools.cc meta/check_local.cc -o /tmp/coai-check` when the parsers change.
#include "agent/backend.h"
#include "agent/tools.h"

#include <cstdio>
#include <string>

static int fails;

static void expect(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "fail: %s\n", msg);
    ++fails;
  }
}

int main() {
  std::string acc;
  const char* chunks[] = {"{", "\"command\":", "\"ip", " addr", " show", "\"", "}"};
  for (const char* c : chunks) acc = coalesce_tool_args(acc, c);
  expect(acc == "{\"command\":\"ip addr show\"}", "coalesce fragments");
  expect(last_json_object(acc) == acc, "last object of complete json");
  expect(last_json_object("{") == "{", "incomplete object stays raw");

  ToolCall t = tool_from_json("shell", acc);
  expect(t.name == "shell" && t.command == "ip addr show", "parse command");
  expect(tool_call_ok(t), "ok command");
  ToolCall empty = tool_from_json("shell", "{}");
  expect(!tool_call_ok(empty), "empty command rejected");
  ToolCall alias = tool_from_json("bash", "{\"cmd\":\"hostname\"}");
  expect(alias.name == "shell" && alias.command == "hostname", "cmd alias");

  auto fences = parse_bash_fences("look:\n```bash\nip -4 addr\n```\n");
  expect(fences.size() == 1 && fences[0].command == "ip -4 addr", "bash fence");
  auto xml = parse_tool_calls("<tool name=\"shell\">\ncommand: hostname\n</tool>");
  expect(xml.size() == 1 && xml[0].command == "hostname", "xml command");

  std::string schema = tools_schema();
  expect(schema.find("\"name\":\"shell\"") != std::string::npos, "schema has shell");
  expect(schema.find("\"name\":\"todo\"") == std::string::npos, "schema dropped todo");
  expect(schema.find("\"name\":\"wait\"") == std::string::npos, "schema dropped wait");

  if (fails) {
    std::fprintf(stderr, "%d failed\n", fails);
    return 1;
  }
  std::puts("ok");
  return 0;
}

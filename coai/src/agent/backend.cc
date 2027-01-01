#include "agent/backend.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <fstream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

std::string json_escape(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == '"' || c == '\\') {
      o += '\\';
      o += static_cast<char>(c);
      ++i;
      continue;
    }
    if (c == '\n') {
      o += "\\n";
      ++i;
      continue;
    }
    if (c == '\r') {
      o += "\\r";
      ++i;
      continue;
    }
    if (c == '\t') {
      o += "\\t";
      ++i;
      continue;
    }
    if (c < 32) {
      ++i;
      continue;
    }
    if (c < 0x80) {
      o += static_cast<char>(c);
      ++i;
      continue;
    }
    int need = 0;
    unsigned cp = 0;
    if ((c & 0xe0) == 0xc0) {
      need = 2;
      cp = c & 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
      need = 3;
      cp = c & 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
      need = 4;
      cp = c & 0x07;
    }
    bool ok = need >= 2 && i + static_cast<size_t>(need) <= s.size();
    if (ok) {
      for (int k = 1; k < need; ++k) {
        unsigned char n = static_cast<unsigned char>(s[i + static_cast<size_t>(k)]);
        if ((n & 0xc0) != 0x80) {
          ok = false;
          break;
        }
        cp = (cp << 6) | (n & 0x3f);
      }
    }
    if (ok) {
      if ((need == 2 && cp < 0x80) || (need == 3 && cp < 0x800) || (need == 4 && cp < 0x10000) ||
          cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
        ok = false;
    }
    if (ok) {
      o.append(s, i, static_cast<size_t>(need));
      i += static_cast<size_t>(need);
    } else {
      o += "\\uFFFD";
      ++i;
    }
  }
  return o;
}

static void utf8_append(std::string* o, unsigned cp) {
  if (cp < 0x80) {
    *o += static_cast<char>(cp);
  } else if (cp < 0x800) {
    *o += static_cast<char>(0xc0 | (cp >> 6));
    *o += static_cast<char>(0x80 | (cp & 0x3f));
  } else if (cp < 0x10000) {
    *o += static_cast<char>(0xe0 | (cp >> 12));
    *o += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
    *o += static_cast<char>(0x80 | (cp & 0x3f));
  } else {
    *o += static_cast<char>(0xf0 | (cp >> 18));
    *o += static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
    *o += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
    *o += static_cast<char>(0x80 | (cp & 0x3f));
  }
}

static int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::string json_unescape(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      char n = s[++i];
      if (n == 'n')
        o += '\n';
      else if (n == 't')
        o += '\t';
      else if (n == 'r')
        o += '\r';
      else if (n == 'b')
        o += '\b';
      else if (n == 'f')
        o += '\f';
      else if (n == 'u' && i + 4 < s.size()) {
        unsigned cp = 0;
        bool ok = true;
        for (int k = 0; k < 4; ++k) {
          int d = hex_digit(s[i + 1 + k]);
          if (d < 0) {
            ok = false;
            break;
          }
          cp = (cp << 4) | static_cast<unsigned>(d);
        }
        if (ok) {
          i += 4;
          utf8_append(&o, cp);
          continue;
        }
        o += n;
      } else
        o += n;
      continue;
    }
    o += s[i];
  }
  return o;
}

static size_t json_skip_ws(const std::string& s, size_t p) {
  while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) ++p;
  return p;
}

bool json_string(const std::string& src, const char* key, std::string* out) {
  std::string pat = std::string("\"") + key + "\"";
  size_t p = 0;
  size_t found = std::string::npos;
  while (p < src.size()) {
    size_t at = src.find(pat, p);
    if (at == std::string::npos) break;
    size_t after = at + pat.size();
    after = json_skip_ws(src, after);
    if (after < src.size() && src[after] == ':') {
      found = after;
      break;
    }
    p = at + 1;
  }
  if (found == std::string::npos) return false;
  size_t q = json_skip_ws(src, found + 1);
  if (q >= src.size() || src[q] != '"') return false;
  ++q;
  size_t b = q;
  while (q < src.size()) {
    if (src[q] == '\\' && q + 1 < src.size()) {
      q += 2;
      continue;
    }
    if (src[q] == '"') {
      *out = json_unescape(src.substr(b, q - b));
      return true;
    }
    ++q;
  }
  *out = json_unescape(src.substr(b));
  return !out->empty();
}

static bool extract_json_object(const std::string& s, size_t from, std::string* out) {
  size_t i = from;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
  if (i >= s.size() || s[i] != '{') return false;
  size_t start = i;
  int depth = 0;
  bool in_str = false;
  for (; i < s.size(); ++i) {
    char c = s[i];
    if (in_str) {
      if (c == '\\' && i + 1 < s.size()) {
        ++i;
        continue;
      }
      if (c == '"') in_str = false;
      continue;
    }
    if (c == '"')
      in_str = true;
    else if (c == '{')
      ++depth;
    else if (c == '}') {
      --depth;
      if (depth == 0) {
        *out = s.substr(start, i + 1 - start);
        return true;
      }
    }
  }
  return false;
}

std::string last_json_object(const std::string& s) {
  std::string best;
  bool any = false;
  size_t i = 0;
  bool in_str = false;
  while (i < s.size()) {
    char c = s[i];
    if (in_str) {
      if (c == '\\' && i + 1 < s.size()) {
        i += 2;
        continue;
      }
      if (c == '"') in_str = false;
      ++i;
      continue;
    }
    if (c == '"') {
      in_str = true;
      ++i;
      continue;
    }
    if (c == '{') {
      std::string t;
      if (!extract_json_object(s, i, &t)) break;
      best = t;
      any = true;
      i += t.size();
      continue;
    }
    ++i;
  }
  if (any) return best;
  if (s.find_first_not_of(" \t\r\n") == std::string::npos) return "{}";
  return s;
}

std::string coalesce_tool_args(const std::string& prev, const std::string& chunk) {
  // llama.cpp streams argument fragments ("{", "\"command\":", ...). Concatenate;
  // last_json_object runs when the call is applied. Do not treat "{" as "{}".
  return prev + chunk;
}

bool json_int(const std::string& src, const char* key, int* out) {
  std::string pat = std::string("\"") + key + "\"";
  size_t p = src.find(pat);
  if (p == std::string::npos) return false;
  p = src.find(':', p + pat.size());
  if (p == std::string::npos) return false;
  p = json_skip_ws(src, p + 1);
  if (p >= src.size()) return false;
  *out = std::atoi(src.c_str() + static_cast<std::ptrdiff_t>(p));
  return true;
}

int ctx_limit() {
  const char* v = std::getenv("COAI_CTX");
  if (v && v[0]) {
    int n = std::atoi(v);
    if (n > 1024) return n;
  }
  v = std::getenv("COAI_BACKEND");
  if (v && std::strcmp(v, "grok") == 0) return 131072;
  return 8192;
}

int max_tokens() {
  const char* v = std::getenv("COAI_MAX_TOKENS");
  if (v && v[0]) {
    int n = std::atoi(v);
    if (n > 64) return n;
  }
  int ctx = ctx_limit();
  int n = ctx / 8;
  if (n < 256) n = 256;
  if (n > 1024) n = 1024;
  if (n > ctx / 4) n = ctx / 4;
  return n;
}

size_t tokens_of(const std::string& s) { return (s.size() + 2) / 3; }

size_t request_tokens(const std::vector<AgentMsg>& msgs) {
  // Chat templates expand `tools` into the prompt; count them twice plus overhead.
  size_t n = tokens_of(tools_schema()) * 2 + 256;
  n += tokens_of(messages_json(msgs));
  return n;
}

std::string messages_json(const std::vector<AgentMsg>& msgs) {
  std::string o = "[";
  for (size_t i = 0; i < msgs.size(); ++i) {
    if (i) o += ',';
    const AgentMsg& m = msgs[i];
    o += "{\"role\":\"";
    o += json_escape(m.role);
    o += "\"";
    if (m.role == "tool") {
      o += ",\"tool_call_id\":\"";
      o += json_escape(m.tool_id);
      o += "\",\"content\":\"";
      o += json_escape(m.content);
      o += "\"}";
      continue;
    }
    if (!m.tool_calls.empty()) {
      o += ",\"content\":";
      if (m.content.empty())
        o += "null";
      else {
        o += "\"";
        o += json_escape(m.content);
        o += "\"";
      }
      o += ",\"tool_calls\":[";
      for (size_t t = 0; t < m.tool_calls.size(); ++t) {
        if (t) o += ',';
        const AgentToolCall& c = m.tool_calls[t];
        o += "{\"id\":\"";
        o += json_escape(c.id.empty() ? ("call_" + std::to_string(t)) : c.id);
        o += "\",\"type\":\"function\",\"function\":{\"name\":\"";
        o += json_escape(c.name);
        o += "\",\"arguments\":\"";
        std::string args = last_json_object(c.args);
        if (args.empty()) args = "{}";
        o += json_escape(args);
        o += "\"}}";
      }
      o += "]}";
      continue;
    }
    o += ",\"content\":\"";
    o += json_escape(m.content);
    o += "\"}";
  }
  o += "]";
  return o;
}

static void apply_tool_delta(const std::string& line, std::vector<AgentToolCall>* tools) {
  int idx = 0;
  bool has_idx = json_int(line, "index", &idx);
  std::string id, name, args;
  bool has_name = json_string(line, "name", &name);
  bool has_args = json_string(line, "arguments", &args);
  bool has_id = json_string(line, "id", &id);
  if (!has_idx && !has_name && !has_args && !has_id) return;
  if (idx < 0) idx = 0;
  if (static_cast<size_t>(idx) >= tools->size()) tools->resize(static_cast<size_t>(idx) + 1);
  AgentToolCall& c = (*tools)[static_cast<size_t>(idx)];
  if (has_id && !id.empty()) c.id = id;
  if (has_name && !name.empty()) c.name = name;
  if (has_args && !args.empty()) c.args = coalesce_tool_args(c.args, args);
}

void sse_apply(const std::string& line, std::string* content, std::vector<AgentToolCall>* tools) {
  if (line.empty() || line == "[DONE]") return;
  std::string v;
  if (json_string(line, "content", &v) && !v.empty()) *content += v;
  if (line.find("tool_calls") != std::string::npos || line.find("\"function\"") != std::string::npos)
    apply_tool_delta(line, tools);
}

bool http_post(const std::string& url, const std::string& key, const std::string& body, AgentReq* out) {
  char tmp[] = "/tmp/coaiXXXXXX";
  int tfd = mkstemp(tmp);
  if (tfd < 0) {
    out->err = "tmp failed";
    return false;
  }
  ssize_t wr = write(tfd, body.data(), body.size());
  (void)wr;
  close(tfd);

  int fds[2];
  if (pipe(fds) < 0) {
    unlink(tmp);
    out->err = "pipe failed";
    return false;
  }
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    unlink(tmp);
    out->err = "fork failed";
    return false;
  }
  if (pid == 0) {
    close(fds[0]);
    dup2(fds[1], 1);
    dup2(fds[1], 2);
    close(fds[1]);
    std::string dflag = std::string("@") + tmp;
    if (!key.empty()) {
      std::string auth = std::string("Authorization: Bearer ") + key;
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
  out->fd = fds[0];
  out->pid = pid;
  out->path = tmp;
  return true;
}

namespace {

std::string env_or(const char* a, const char* b = nullptr) {
  const char* v = std::getenv(a);
  if (v && v[0]) return v;
  if (b) {
    v = std::getenv(b);
    if (v && v[0]) return v;
  }
  return {};
}

std::string chat_url(std::string base) {
  if (base.empty()) return base;
  if (base.back() == '/') base.pop_back();
  if (base.find("/chat/completions") == std::string::npos) base += "/chat/completions";
  return base;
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

void grok_creds(std::string* base, std::string* key, std::string* model) {
  *base = "https://api.x.ai/v1";
  *key = {};
  *model = "grok-4.6";
  const char* home = std::getenv("HOME");
  if (home && home[0]) {
    std::ifstream in(std::string(home) + "/.grok/config.toml");
    if (in) {
      std::ostringstream ss;
      ss << in.rdbuf();
      std::string t = ss.str();
      std::string def = toml_quoted(t, "default");
      std::string url = toml_quoted(t, "base_url");
      std::string k = toml_quoted(t, "api_key");
      std::string m = toml_quoted(t, "model");
      if (!url.empty()) *base = url;
      if (!k.empty()) *key = k;
      if (!def.empty())
        *model = def;
      else if (!m.empty())
        *model = m;
    }
  }
  std::string b = env_or("XAI_BASE_URL");
  if (!b.empty()) *base = b;
  std::string k = env_or("XAI_API_KEY");
  if (!k.empty()) *key = k;
  std::string m = env_or("XAI_MODEL");
  if (!m.empty()) *model = m;
}

}  // namespace

bool grok_configured() {
  const char* be = std::getenv("COAI_BACKEND");
  if (be && std::strcmp(be, "grok") == 0) return false;
  std::string base, key, model;
  grok_creds(&base, &key, &model);
  return !key.empty();
}

std::string tools_schema() {
  std::string s =
      "["
      "{\"type\":\"function\",\"function\":{\"name\":\"shell\",\"description\":"
      "\"Run a bash command in a new subshell. cd and env do not persist. Never pass an empty command.\","
      "\"parameters\":{\"type\":\"object\",\"properties\":{"
      "\"command\":{\"type\":\"string\"}"
      "},\"required\":[\"command\"]}}},"
      "{\"type\":\"function\",\"function\":{\"name\":\"read\",\"description\":"
      "\"Read a file under the workspace. offset/limit are 1-based line numbers.\","
      "\"parameters\":{\"type\":\"object\",\"properties\":{"
      "\"path\":{\"type\":\"string\"},\"offset\":{\"type\":\"integer\"},\"limit\":{\"type\":\"integer\"}"
      "},\"required\":[\"path\"]}}},"
      "{\"type\":\"function\",\"function\":{\"name\":\"write\",\"description\":"
      "\"Create or overwrite a file. New files go under .ai-mini/ in the current directory. "
      "Existing files keep their path. Pass the raw file body, no markdown fences.\","
      "\"parameters\":{\"type\":\"object\",\"properties\":{"
      "\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}"
      "},\"required\":[\"path\",\"content\"]}}},"
      "{\"type\":\"function\",\"function\":{\"name\":\"str_replace\",\"description\":"
      "\"Replace old_string with new_string. Fails if not unique unless replace_all is true.\","
      "\"parameters\":{\"type\":\"object\",\"properties\":{"
      "\"path\":{\"type\":\"string\"},\"old_string\":{\"type\":\"string\"},\"new_string\":{\"type\":\"string\"},"
      "\"replace_all\":{\"type\":\"boolean\"}"
      "},\"required\":[\"path\",\"old_string\",\"new_string\"]}}},"
      "{\"type\":\"function\",\"function\":{\"name\":\"grep\",\"description\":"
      "\"Search files (ripgrep if present). glob is optional (e.g. *.cc).\","
      "\"parameters\":{\"type\":\"object\",\"properties\":{"
      "\"pattern\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"glob\":{\"type\":\"string\"}"
      "},\"required\":[\"pattern\"]}}}";
  if (grok_configured()) {
    s += ",{\"type\":\"function\",\"function\":{\"name\":\"grok\",\"description\":"
         "\"Ask cloud Grok when the local model cannot do the task: too hard, too "
         "long for this context, needs current web knowledge, or the user asked for "
         "Grok. Pass the full question plus any needed file excerpts. The reply comes "
         "back here; then use local tools to apply it.\","
         "\"parameters\":{\"type\":\"object\",\"properties\":{"
         "\"prompt\":{\"type\":\"string\"}"
         "},\"required\":[\"prompt\"]}}}";
  }
  s += "]";
  return s;
}

std::string grok_ask(const std::string& prompt) {
  std::string base, key, model;
  grok_creds(&base, &key, &model);
  if (key.empty()) return "error: set XAI_API_KEY (or ~/.grok/config.toml)";
  std::string body = "{\"model\":\"";
  body += json_escape(model);
  body += "\",\"stream\":false,\"max_tokens\":4096,\"messages\":[{\"role\":\"user\",\"content\":\"";
  body += json_escape(prompt);
  body += "\"}]}";
  AgentReq g;
  if (!http_post(chat_url(base), key, body, &g)) {
    return g.err.empty() ? std::string("error: grok request failed") : ("error: " + g.err);
  }
  std::string acc;
  char buf[4096];
  for (;;) {
    ssize_t n = ::read(g.fd, buf, sizeof(buf));
    if (n > 0) {
      acc.append(buf, static_cast<size_t>(n));
      continue;
    }
    if (n == 0) break;
    if (errno == EINTR) continue;
    break;
  }
  if (g.fd >= 0) close(g.fd);
  if (g.pid > 0) {
    int st = 0;
    waitpid(g.pid, &st, 0);
  }
  if (!g.path.empty()) unlink(g.path.c_str());
  std::string content;
  json_string(acc, "content", &content);
  if (content.empty()) {
    std::string msg;
    if (json_string(acc, "message", &msg) && !msg.empty()) return "error: " + msg;
    if (acc.size() > 2000) acc.resize(2000);
    return acc.empty() ? std::string("error: empty grok reply") : acc;
  }
  return content;
}

bool grok_start(const std::vector<AgentMsg>& msgs, AgentReq* out) {
  std::string base, key, model;
  grok_creds(&base, &key, &model);
  std::string b = env_or("COAI_BASE_URL", "XAI_BASE_URL");
  if (!b.empty()) base = b;
  std::string k = env_or("COAI_API_KEY", "XAI_API_KEY");
  if (!k.empty()) key = k;
  std::string m = env_or("COAI_MODEL", "XAI_MODEL");
  if (!m.empty()) model = m;
  if (key.empty()) {
    out->err = "set XAI_API_KEY (or COAI_API_KEY)";
    return false;
  }
  std::string body = "{\"model\":\"";
  body += json_escape(model);
  body += "\",\"stream\":true,\"max_tokens\":";
  body += std::to_string(max_tokens());
  body += ",\"tools\":";
  body += tools_schema();
  body += ",\"messages\":";
  body += messages_json(msgs);
  body += "}";
  return http_post(chat_url(base), key, body, out);
}

bool qwen_start(const std::vector<AgentMsg>& msgs, AgentReq* out) {
  std::string base = env_or("COAI_BASE_URL");
  if (base.empty()) base = "http://127.0.0.1:9931/v1";
  std::string key = env_or("COAI_API_KEY");
  std::string model = env_or("COAI_MODEL");
  if (model.empty()) model = "qwen4";
  std::string body = "{\"model\":\"";
  body += json_escape(model);
  body += "\",\"stream\":true,\"max_tokens\":";
  body += std::to_string(max_tokens());
  body += ",\"chat_template_kwargs\":{\"enable_thinking\":false},\"tools\":";
  body += tools_schema();
  body += ",\"messages\":";
  body += messages_json(msgs);
  body += "}";
  return http_post(chat_url(base), key, body, out);
}

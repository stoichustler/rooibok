/* Uos terminal agent for AIbox llama-server. tgpt -s loop, no TUI.
 * Path: this binary -> 127.0.0.1:8080 -> rbk-ivc vsock 4:8080 -> llama-server.
 * Model emits <cmd>…</cmd>; we run /bin/sh -c and feed stdout/stderr back.
 */

#define _GNU_SOURCE

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_URL "http://127.0.0.1:8080/v1/chat/completions"
#define DEFAULT_MODEL "Qwen3-0.6B"
#define CFG_PATH "/etc/aimini.cfg"
#define MAX_MESSAGES 16
#define MAX_STEPS 8
#define CMD_OUT_MAX 4000
#define SOUL_PATH "/etc/aimini/SOUL.md"
#define USER_PATH "/etc/aimini/USER.md"
#define MEMORY_PATH "/var/lib/aimini/MEMORY.md"
#define MEMORY_MAX 4096
#define PROMPT_MAX 8192

static const char AGENT_PROMPT_FALLBACK[] =
	"You are aimini, a personal assistant on Rooibok Uos (BusyBox ash, Linux aarch64).\n"
	"Helpful, concise, accurate. User privacy first.\n"
	"When a real shell command must be run, output exactly one <cmd>COMMAND</cmd> "
	"(one command per reply). Do not put stories, names, or ordinary text in <cmd>. "
	"Plain text if no command.\n"
	"To remember a fact, run: mkdir -p /var/lib/aimini; echo FACT >> /var/lib/aimini/MEMORY.md\n";

#define HDR_MAX 8192
#define BODY_MAX (256 * 1024)
#define LINE_MAX 8192

struct url {
	char host[128];
	uint16_t port;
	char path[256];
};

struct msg {
	char *role;
	char *content;
};

struct args {
	struct url url;
	char model[64];
	bool stream;
	bool agent;
	bool yes;
	char *prompt;
};

struct cfg {
	char url[256];
	char model[64];
	int stream; /* -1 unset */
	int agent;
	int yes;
};

static void die_usage(void)
{
	fputs(
		"aimini — terminal agent for AIbox llama-server (tgpt -s loop)\n"
		"\n"
		"  aimini                 agent REPL (exit / quit / Ctrl-D)\n"
		"  aimini \"hello\"         one shot, then the agent loop\n"
		"  aimini --chat          chat only (no <cmd> execution)\n"
		"\n"
		"  --url URL              default " DEFAULT_URL "\n"
		"  --model NAME           default " DEFAULT_MODEL "\n"
		"  --no-stream            wait for the full reply\n"
		"  -s, --agent            agent loop (default)\n"
		"  --chat                 no commands\n"
		"  -y, --yes              run <cmd> without asking\n"
		"  -h, --help\n"
		"\n"
		"  " CFG_PATH "             key=value (CLI wins). Missing file is ok.\n"
		"                         model, url, stream, agent, yes\n",
		stderr);
	exit(2);
}

static void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);

	if (!p) {
		fprintf(stderr, "aimini: out of memory\n");
		exit(1);
	}
	return p;
}

static char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *p = xmalloc(n);

	memcpy(p, s, n);
	return p;
}

static void trim_crlf(char *s)
{
	size_t n = strlen(s);

	while (n && (s[n - 1] == '\n' || s[n - 1] == '\r'))
		s[--n] = 0;
}

static char *unquote(char *s)
{
	size_t n = strlen(s);

	if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') || (s[0] == '\'' && s[n - 1] == '\''))) {
		s[n - 1] = 0;
		return s + 1;
	}
	return s;
}

static int parse_bool(const char *s, const char *key, int *out)
{
	if (!strcmp(s, "1") || !strcmp(s, "true") || !strcmp(s, "yes") || !strcmp(s, "on")) {
		*out = 1;
		return 0;
	}
	if (!strcmp(s, "0") || !strcmp(s, "false") || !strcmp(s, "no") || !strcmp(s, "off")) {
		*out = 0;
		return 0;
	}
	fprintf(stderr, "aimini: %s: want true/false, got %s\n", key, s);
	return -1;
}

static int parse_url(const char *s, struct url *u)
{
	const char *rest, *slash, *colon;
	char hostport[192];
	size_t n;

	if (strncmp(s, "http://", 7)) {
		fprintf(stderr, "aimini: only http:// URLs (llama-server is local HTTP)\n");
		return -1;
	}
	rest = s + 7;
	slash = strchr(rest, '/');
	if (slash) {
		n = (size_t)(slash - rest);
		if (n >= sizeof(hostport))
			return -1;
		memcpy(hostport, rest, n);
		hostport[n] = 0;
		if (strlen(slash) >= sizeof(u->path))
			return -1;
		strcpy(u->path, slash);
	} else {
		if (strlen(rest) >= sizeof(hostport))
			return -1;
		strcpy(hostport, rest);
		strcpy(u->path, "/");
	}
	if (!hostport[0]) {
		fprintf(stderr, "aimini: empty host\n");
		return -1;
	}
	colon = strrchr(hostport, ':');
	if (colon && strchr(hostport, ':') == colon) {
		n = (size_t)(colon - hostport);
		if (n >= sizeof(u->host))
			return -1;
		memcpy(u->host, hostport, n);
		u->host[n] = 0;
		u->port = (uint16_t)atoi(colon + 1);
		if (!u->port) {
			fprintf(stderr, "aimini: bad port\n");
			return -1;
		}
	} else {
		if (strlen(hostport) >= sizeof(u->host))
			return -1;
		strcpy(u->host, hostport);
		u->port = 80;
	}
	return 0;
}

static int load_cfg(const char *path, struct cfg *c)
{
	FILE *f;
	char line[512];
	int n = 0;

	memset(c, 0, sizeof(*c));
	c->stream = -1;
	c->agent = -1;
	c->yes = -1;
	f = fopen(path, "r");
	if (!f) {
		if (errno == ENOENT)
			return 0;
		fprintf(stderr, "aimini: %s: %s\n", path, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof(line), f)) {
		char *eq, *k, *v;

		n++;
		trim_crlf(line);
		k = line;
		while (*k == ' ' || *k == '\t')
			k++;
		if (!*k || *k == '#')
			continue;
		eq = strchr(k, '=');
		if (!eq) {
			fprintf(stderr, "aimini: %s: line %d: need key=value\n", path, n);
			fclose(f);
			return -1;
		}
		*eq = 0;
		v = eq + 1;
		while (*v == ' ' || *v == '\t')
			v++;
		for (char *p = k + strlen(k); p > k && (p[-1] == ' ' || p[-1] == '\t'); p--)
			p[-1] = 0;
		v = unquote(v);
		if (!strcmp(k, "model")) {
			if (strlen(v) >= sizeof(c->model)) {
				fclose(f);
				return -1;
			}
			strcpy(c->model, v);
		} else if (!strcmp(k, "url")) {
			if (strlen(v) >= sizeof(c->url)) {
				fclose(f);
				return -1;
			}
			strcpy(c->url, v);
		} else if (!strcmp(k, "stream")) {
			if (parse_bool(v, "stream", &c->stream)) {
				fclose(f);
				return -1;
			}
		} else if (!strcmp(k, "agent")) {
			if (parse_bool(v, "agent", &c->agent)) {
				fclose(f);
				return -1;
			}
		} else if (!strcmp(k, "yes")) {
			if (parse_bool(v, "yes", &c->yes)) {
				fclose(f);
				return -1;
			}
		} else if (!strcmp(k, "chat")) {
			int chat;

			if (parse_bool(v, "chat", &chat)) {
				fclose(f);
				return -1;
			}
			c->agent = !chat;
		} else {
			fprintf(stderr, "aimini: %s: line %d: unknown key %s\n", path, n, k);
			fclose(f);
			return -1;
		}
	}
	fclose(f);
	return 0;
}

static int parse_args(int argc, char **argv, struct args *a)
{
	struct cfg c;
	const char *url = DEFAULT_URL;
	int i;

	if (load_cfg(CFG_PATH, &c))
		return -1;
	memset(a, 0, sizeof(*a));
	if (c.url[0])
		url = c.url;
	if (c.model[0])
		snprintf(a->model, sizeof(a->model), "%s", c.model);
	else
		strcpy(a->model, DEFAULT_MODEL);
	a->stream = c.stream < 0 ? true : (bool)c.stream;
	a->agent = c.agent < 0 ? true : (bool)c.agent;
	a->yes = c.yes < 0 ? false : (bool)c.yes;
	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help"))
			die_usage();
		if (!strcmp(argv[i], "--url")) {
			if (++i >= argc) {
				fprintf(stderr, "aimini: --url needs a value\n");
				return -1;
			}
			url = argv[i];
		} else if (!strcmp(argv[i], "--model")) {
			if (++i >= argc) {
				fprintf(stderr, "aimini: --model needs a value\n");
				return -1;
			}
			snprintf(a->model, sizeof(a->model), "%s", argv[i]);
		} else if (!strcmp(argv[i], "--no-stream")) {
			a->stream = false;
		} else if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "--agent")) {
			a->agent = true;
		} else if (!strcmp(argv[i], "--chat")) {
			a->agent = false;
		} else if (!strcmp(argv[i], "-y") || !strcmp(argv[i], "--yes")) {
			a->yes = true;
		} else if (!strcmp(argv[i], "-i")) {
			continue;
		} else if (argv[i][0] == '-') {
			fprintf(stderr, "aimini: unknown flag %s\n", argv[i]);
			return -1;
		} else if (a->prompt) {
			fprintf(stderr, "aimini: one prompt only; extra args are flags\n");
			return -1;
		} else {
			a->prompt = argv[i];
		}
	}
	return parse_url(url, &a->url);
}

/* ---- history ---- */

static void hist_free(struct msg *h, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		free(h[i].role);
		free(h[i].content);
	}
}

static void hist_trim(struct msg *h, int *n)
{
	int keep = (*n > 0 && !strcmp(h[0].role, "system")) ? 1 : 0;

	while (*n > MAX_MESSAGES && *n > keep + 1) {
		free(h[keep].role);
		free(h[keep].content);
		memmove(&h[keep], &h[keep + 1], (size_t)(*n - keep - 1) * sizeof(h[0]));
		(*n)--;
	}
}

static int hist_push(struct msg *h, int *n, const char *role, const char *content)
{
	if (*n >= MAX_MESSAGES + 4)
		hist_trim(h, n);
	h[*n].role = xstrdup(role);
	h[*n].content = xstrdup(content);
	(*n)++;
	hist_trim(h, n);
	return 0;
}

static void hist_pop(struct msg *h, int *n)
{
	if (*n <= 0)
		return;
	(*n)--;
	free(h[*n].role);
	free(h[*n].content);
}

/* ---- JSON / HTTP bits ---- */

static void json_escape_to(FILE *f, const char *s)
{
	unsigned char c;

	while ((c = (unsigned char)*s++)) {
		switch (c) {
		case '"':
			fputs("\\\"", f);
			break;
		case '\\':
			fputs("\\\\", f);
			break;
		case '\n':
			fputs("\\n", f);
			break;
		case '\r':
			fputs("\\r", f);
			break;
		case '\t':
			fputs("\\t", f);
			break;
		default:
			if (c < 0x20)
				fprintf(f, "\\u%04x", c);
			else
				fputc(c, f);
			break;
		}
	}
}

static char *request_body(const char *model, struct msg *h, int n, bool stream)
{
	char *buf = NULL;
	size_t sz = 0;
	FILE *f = open_memstream(&buf, &sz);
	int i;

	if (!f)
		return NULL;
	fputs("{\"model\":\"", f);
	json_escape_to(f, model);
	fputs("\",\"messages\":[", f);
	for (i = 0; i < n; i++) {
		if (i)
			fputc(',', f);
		fputs("{\"role\":\"", f);
		json_escape_to(f, h[i].role);
		fputs("\",\"content\":\"", f);
		json_escape_to(f, h[i].content);
		fputs("\"}", f);
	}
	fprintf(f, "],\"stream\":%s,\"chat_template_kwargs\":{\"enable_thinking\":false}}",
		stream ? "true" : "false");
	fclose(f);
	return buf;
}

static int parse_json_string(const char *s, char *out, size_t cap)
{
	size_t o = 0;

	while (*s) {
		if (*s == '"') {
			if (o < cap)
				out[o] = 0;
			return 0;
		}
		if (*s == '\\') {
			s++;
			if (!*s)
				return -1;
			if (o + 1 >= cap)
				return -1;
			switch (*s) {
			case '"':
			case '\\':
			case '/':
				out[o++] = *s;
				break;
			case 'n':
				out[o++] = '\n';
				break;
			case 'r':
				out[o++] = '\r';
				break;
			case 't':
				out[o++] = '\t';
				break;
			case 'u': {
				char hex[5] = {0};
				unsigned cp;
				int i;

				for (i = 0; i < 4; i++) {
					if (!isxdigit((unsigned char)s[1 + i]))
						return -1;
					hex[i] = s[1 + i];
				}
				cp = (unsigned)strtoul(hex, NULL, 16);
				s += 4;
				if (cp < 0x80) {
					out[o++] = (char)cp;
				} else if (cp < 0x800) {
					if (o + 2 >= cap)
						return -1;
					out[o++] = (char)(0xc0 | (cp >> 6));
					out[o++] = (char)(0x80 | (cp & 0x3f));
				} else {
					if (o + 3 >= cap)
						return -1;
					out[o++] = (char)(0xe0 | (cp >> 12));
					out[o++] = (char)(0x80 | ((cp >> 6) & 0x3f));
					out[o++] = (char)(0x80 | (cp & 0x3f));
				}
				break;
			}
			default:
				return -1;
			}
			s++;
			continue;
		}
		if (o + 1 >= cap)
			return -1;
		out[o++] = *s++;
	}
	return -1;
}

static int json_string_after(const char *hay, const char *key, char *out, size_t cap)
{
	char pat[64];
	const char *p, *from = hay;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	while ((p = strstr(from, pat))) {
		const char *rest = p + strlen(pat);

		while (*rest == ' ' || *rest == '\t')
			rest++;
		if (*rest != ':') {
			from = p + 1;
			continue;
		}
		rest++;
		while (*rest == ' ' || *rest == '\t')
			rest++;
		if (!strncmp(rest, "null", 4))
			return -1;
		if (*rest != '"') {
			from = p + 1;
			continue;
		}
		return parse_json_string(rest + 1, out, cap);
	}
	return -1;
}

static int delta_content(const char *json, char *out, size_t cap)
{
	const char *d = strstr(json, "\"delta\"");

	if (d)
		return json_string_after(d, "content", out, cap);
	return json_string_after(json, "content", out, cap);
}

static int assistant_text(const char *json, char *out, size_t cap)
{
	const char *m = strstr(json, "\"message\"");

	if (m && json_string_after(m, "content", out, cap) == 0)
		return 0;
	return json_string_after(json, "content", out, cap);
}

struct rdr {
	int fd;
	char buf[4096];
	size_t off, end;
	int eof;
	int chunked;
	size_t chunk_left;
	int chunks_done;
};

static int rdr_fill(struct rdr *r)
{
	ssize_t n;

	if (r->eof)
		return 0;
	if (r->off && r->off < r->end)
		memmove(r->buf, r->buf + r->off, r->end - r->off);
	r->end -= r->off;
	r->off = 0;
	n = read(r->fd, r->buf + r->end, sizeof(r->buf) - r->end);
	if (n < 0) {
		if (errno == EINTR)
			return rdr_fill(r);
		return -1;
	}
	if (n == 0) {
		r->eof = 1;
		return 0;
	}
	r->end += (size_t)n;
	return 1;
}

static int rdr_getc_raw(struct rdr *r)
{
	if (r->off >= r->end) {
		if (rdr_fill(r) <= 0)
			return -1;
	}
	return (unsigned char)r->buf[r->off++];
}

static int rdr_getc(struct rdr *r)
{
	int c;

	if (!r->chunked)
		return rdr_getc_raw(r);
	if (r->chunks_done)
		return -1;
	if (r->chunk_left == 0) {
		char line[32];
		size_t n = 0;
		unsigned long sz;
		char *end;

		for (;;) {
			c = rdr_getc_raw(r);
			if (c < 0)
				return -1;
			if (c == '\n')
				break;
			if (c == '\r')
				continue;
			if (n + 1 < sizeof(line))
				line[n++] = (char)c;
		}
		line[n] = 0;
		sz = strtoul(line, &end, 16);
		if (end == line)
			return -1;
		if (sz == 0) {
			/* trailers until blank line */
			int prev = 0;

			for (;;) {
				c = rdr_getc_raw(r);
				if (c < 0)
					break;
				if (c == '\n' && (prev == '\n' || prev == 0))
					break;
				if (c != '\r')
					prev = c;
			}
			r->chunks_done = 1;
			return -1;
		}
		r->chunk_left = (size_t)sz;
	}
	c = rdr_getc_raw(r);
	if (c < 0)
		return -1;
	r->chunk_left--;
	if (r->chunk_left == 0) {
		/* CRLF after chunk */
		int a = rdr_getc_raw(r);
		if (a == '\r')
			rdr_getc_raw(r);
	}
	return c;
}

static int rdr_readline(struct rdr *r, char *out, size_t cap)
{
	size_t n = 0;

	for (;;) {
		int c = rdr_getc(r);

		if (c < 0) {
			if (n == 0)
				return 0;
			out[n] = 0;
			return 1;
		}
		if (n + 1 >= cap)
			return -1;
		out[n++] = (char)c;
		if (c == '\n') {
			out[n] = 0;
			return 1;
		}
	}
}

static int rdr_readn(struct rdr *r, char *out, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		int c = rdr_getc(r);

		if (c < 0)
			return -1;
		out[i] = (char)c;
	}
	return 0;
}

static int connect_url(const struct url *u)
{
	int fd;
	struct sockaddr_in a = {0};
	struct timeval tv;

	if (inet_pton(AF_INET, u->host, &a.sin_addr) != 1) {
		fprintf(stderr, "aimini: %s: IP only (no DNS; static glibc)\n", u->host);
		return -1;
	}
	a.sin_family = AF_INET;
	a.sin_port = htons(u->port);
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	tv.tv_sec = 10;
	tv.tv_usec = 0;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
		fprintf(stderr, "aimini: connect %s:%u: %s\n", u->host, u->port, strerror(errno));
		close(fd);
		return -1;
	}
	tv.tv_sec = 300;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	tv.tv_sec = 30;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	return fd;
}

static int write_all(int fd, const void *buf, size_t n)
{
	const unsigned char *p = buf;

	while (n) {
		ssize_t w = write(fd, p, n);

		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (w == 0)
			return -1;
		p += (size_t)w;
		n -= (size_t)w;
	}
	return 0;
}

static int header_has(const char *hdrs, const char *name, const char *want)
{
	char key[64], line[512];
	const char *p = hdrs;

	snprintf(key, sizeof(key), "%s:", name);
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t n = nl ? (size_t)(nl - p) : strlen(p);

		if (n >= sizeof(line))
			n = sizeof(line) - 1;
		memcpy(line, p, n);
		line[n] = 0;
		trim_crlf(line);
		if (!strncasecmp(line, key, strlen(key))) {
			char *v = line + strlen(key);

			while (*v == ' ')
				v++;
			if (strcasestr(v, want))
				return 1;
		}
		p = nl ? nl + 1 : p + strlen(p);
	}
	return 0;
}

static long header_clen(const char *hdrs)
{
	const char *p = hdrs;

	while (*p) {
		const char *nl = strchr(p, '\n');
		char line[128];
		size_t n = nl ? (size_t)(nl - p) : strlen(p);

		if (n >= sizeof(line))
			n = sizeof(line) - 1;
		memcpy(line, p, n);
		line[n] = 0;
		trim_crlf(line);
		if (!strncasecmp(line, "content-length:", 15))
			return strtol(line + 15, NULL, 10);
		p = nl ? nl + 1 : p + strlen(p);
	}
	return -1;
}

static int read_headers(struct rdr *r, int *status, char *hdrs, size_t cap)
{
	char line[LINE_MAX];
	size_t used = 0;
	int first = 1;

	hdrs[0] = 0;
	*status = 0;
	for (;;) {
		if (rdr_readline(r, line, sizeof(line)) <= 0)
			return -1;
		if (first) {
			char *sp = strchr(line, ' ');

			if (!sp)
				return -1;
			*status = atoi(sp + 1);
			first = 0;
			continue;
		}
		if (!strcmp(line, "\r\n") || !strcmp(line, "\n"))
			break;
		if (used + strlen(line) + 1 >= cap)
			return -1;
		strcpy(hdrs + used, line);
		used += strlen(line);
	}
	return 0;
}

static int read_body(struct rdr *r, long clen, char *out, size_t cap)
{
	size_t n = 0;

	if (clen >= 0) {
		if ((size_t)clen >= cap)
			return -1;
		if (rdr_readn(r, out, (size_t)clen))
			return -1;
		out[clen] = 0;
		return 0;
	}
	for (;;) {
		int c = rdr_getc(r);

		if (c < 0)
			break;
		if (n + 1 >= cap)
			return -1;
		out[n++] = (char)c;
	}
	out[n] = 0;
	return 0;
}

static int sse_loop(struct rdr *r, char *acc, size_t cap)
{
	char line[LINE_MAX];
	size_t used = 0;

	acc[0] = 0;
	for (;;) {
		char piece[LINE_MAX];
		char *data;
		int rc = rdr_readline(r, line, sizeof(line));

		if (rc < 0)
			return -1;
		if (rc == 0)
			break;
		trim_crlf(line);
		if (!line[0] || line[0] == ':')
			continue;
		if (strncmp(line, "data:", 5))
			continue;
		data = line + 5;
		while (*data == ' ')
			data++;
		if (!strcmp(data, "[DONE]"))
			break;
		if (delta_content(data, piece, sizeof(piece)) == 0) {
			size_t n = strlen(piece);

			if (used + n >= cap)
				return -1;
			memcpy(acc + used, piece, n);
			used += n;
			acc[used] = 0;
			if (fwrite(piece, 1, n, stdout) != n)
				return -1;
			fflush(stdout);
		} else if (strstr(data, "\"error\"")) {
			if (json_string_after(data, "message", piece, sizeof(piece)) == 0) {
				fprintf(stderr, "aimini: %s\n", piece);
				return -1;
			}
		}
	}
	return 0;
}

static int complete(const struct args *a, struct msg *h, int n, char *out, size_t cap)
{
	char *body;
	char hdr[HDR_MAX];
	char req[1024];
	char host[160];
	int fd, status;
	struct rdr r = {0};
	int chunked, sse;
	long clen;
	int rc = -1;

	out[0] = 0;
	body = request_body(a->model, h, n, a->stream);
	if (!body)
		return -1;
	fd = connect_url(&a->url);
	if (fd < 0) {
		free(body);
		return -1;
	}
	if (a->url.port == 80)
		snprintf(host, sizeof(host), "%s", a->url.host);
	else
		snprintf(host, sizeof(host), "%s:%u", a->url.host, a->url.port);
	snprintf(req, sizeof(req),
		 "POST %s HTTP/1.1\r\n"
		 "Host: %s\r\n"
		 "Content-Type: application/json\r\n"
		 "Content-Length: %zu\r\n"
		 "Accept: %s\r\n"
		 "Connection: close\r\n\r\n",
		 a->url.path, host, strlen(body),
		 a->stream ? "text/event-stream" : "application/json");
	if (write_all(fd, req, strlen(req)) || write_all(fd, body, strlen(body))) {
		fprintf(stderr, "aimini: write: %s\n", strerror(errno));
		goto out;
	}
	r.fd = fd;
	if (read_headers(&r, &status, hdr, sizeof(hdr))) {
		fprintf(stderr, "aimini: empty HTTP reply\n");
		goto out;
	}
	chunked = header_has(hdr, "transfer-encoding", "chunked");
	sse = header_has(hdr, "content-type", "text/event-stream") || a->stream;
	r.chunked = chunked;
	if (status < 200 || status >= 300) {
		char err[BODY_MAX];
		char msg[512];

		if (read_body(&r, header_clen(hdr), err, sizeof(err)))
			snprintf(err, sizeof(err), "(no body)");
		if (json_string_after(err, "message", msg, sizeof(msg)) == 0)
			fprintf(stderr, "aimini: HTTP %d: %s\n", status, msg);
		else
			fprintf(stderr, "aimini: HTTP %d: %s\n", status, err);
		goto out;
	}
	if (sse) {
		if (sse_loop(&r, out, cap)) {
			if (!out[0])
				fprintf(stderr, "aimini: empty stream\n");
			goto out;
		}
		if (out[0] && out[strlen(out) - 1] != '\n')
			putchar('\n');
	} else {
		char raw[BODY_MAX];

		clen = header_clen(hdr);
		if (read_body(&r, clen, raw, sizeof(raw))) {
			fprintf(stderr, "aimini: short body\n");
			goto out;
		}
		if (assistant_text(raw, out, cap)) {
			fprintf(stderr, "aimini: no content in reply: %s\n", raw);
			goto out;
		}
		puts(out);
	}
	rc = 0;
out:
	free(body);
	close(fd);
	return rc;
}

/* ---- cmd extract / shell ---- */

static void strip_think(const char *s, char *out, size_t cap)
{
	size_t o = 0;

	while (*s) {
		const char *t = strstr(s, "<think>");
		const char *e;

		if (!t) {
			size_t n = strlen(s);

			if (o + n >= cap)
				n = cap - 1 - o;
			memcpy(out + o, s, n);
			o += n;
			break;
		}
		{
			size_t n = (size_t)(t - s);

			if (o + n >= cap)
				n = cap - 1 - o;
			memcpy(out + o, s, n);
			o += n;
		}
		e = strstr(t + 7, "</think>");
		if (!e)
			break;
		s = e + 8;
	}
	out[o] = 0;
}

static void trim_cmd(char *out)
{
	char *s = out, *e;

	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	if (!strncmp(s, "$ ", 2))
		s += 2;
	while (*s == ' ' || *s == '\t')
		s++;
	if (s != out)
		memmove(out, s, strlen(s) + 1);
	e = out + strlen(out);
	while (e > out && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r'))
		*--e = 0;
}

static int extract_cmd(const char *text, char *out, size_t cap)
{
	char buf[BODY_MAX];
	char *p, *e, *nl, *body, *end;
	char lang[32];
	size_t n;

	strip_think(text, buf, sizeof(buf));
	p = strstr(buf, "<cmd>");
	if (p) {
		p += 5;
		e = strstr(p, "</cmd>");
		if (e && (size_t)(e - p) < cap) {
			memcpy(out, p, (size_t)(e - p));
			out[e - p] = 0;
			trim_cmd(out);
			return out[0] != 0;
		}
	}
	p = strstr(buf, "```");
	if (!p)
		return 0;
	p += 3;
	nl = strchr(p, '\n');
	if (!nl)
		return 0;
	n = (size_t)(nl - p);
	if (n >= sizeof(lang))
		n = sizeof(lang) - 1;
	memcpy(lang, p, n);
	lang[n] = 0;
	while (n && (lang[n - 1] == ' ' || lang[n - 1] == '\r'))
		lang[--n] = 0;
	if (lang[0] && strcmp(lang, "sh") && strcmp(lang, "bash") &&
	    strcmp(lang, "shell") && strcmp(lang, "ash"))
		return 0;
	body = nl + 1;
	end = strstr(body, "```");
	if (!end || (size_t)(end - body) >= cap)
		return 0;
	memcpy(out, body, (size_t)(end - body));
	out[end - body] = 0;
	trim_cmd(out);
	return out[0] != 0;
}

static int read_line(char *buf, size_t cap)
{
	if (!fgets(buf, (int)cap, stdin))
		return 0;
	trim_crlf(buf);
	return 1;
}

static int confirm(void)
{
	char line[64];

	fputs("run? [y/N] ", stderr);
	fflush(stderr);
	if (!read_line(line, sizeof(line)))
		return 0;
	return !strcasecmp(line, "y") || !strcasecmp(line, "yes");
}

/* Skip y/N for these applets only. Args ok; ;|&`$()<> still need confirm. */
static const char *const CMD_ALLOW[] = {
	"uname", "ls", "cat", "date", NULL
};

static int cmd_allowed(const char *cmd)
{
	const char *end;
	size_t n;
	int i;

	while (*cmd == ' ' || *cmd == '\t')
		cmd++;
	if (!*cmd || strpbrk(cmd, ";|&`$()<>\n"))
		return 0;
	end = cmd;
	while (*end && *end != ' ' && *end != '\t')
		end++;
	n = (size_t)(end - cmd);
	for (i = 0; CMD_ALLOW[i]; i++) {
		if (strlen(CMD_ALLOW[i]) == n && !memcmp(cmd, CMD_ALLOW[i], n))
			return 1;
	}
	return 0;
}

static void run_shell(const char *cmd, char *out, size_t cap)
{
	int pfd[2];
	pid_t pid;
	size_t n = 0;
	int st;

	out[0] = 0;
	if (pipe(pfd) < 0) {
		snprintf(out, cap, "exec: %s\n", strerror(errno));
		return;
	}
	pid = fork();
	if (pid < 0) {
		snprintf(out, cap, "exec: %s\n", strerror(errno));
		close(pfd[0]);
		close(pfd[1]);
		return;
	}
	if (pid == 0) {
		int nfd = open("/dev/null", O_RDONLY);

		if (nfd >= 0) {
			dup2(nfd, 0);
			close(nfd);
		} else {
			close(0);
		}
		dup2(pfd[1], 1);
		dup2(pfd[1], 2);
		close(pfd[0]);
		close(pfd[1]);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	close(pfd[1]);
	for (;;) {
		char tmp[512];
		ssize_t r = read(pfd[0], tmp, sizeof(tmp));

		if (r < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (r == 0)
			break;
		if (n + (size_t)r >= cap - 64)
			r = (ssize_t)(cap - 64 - n);
		if (r > 0) {
			memcpy(out + n, tmp, (size_t)r);
			n += (size_t)r;
			out[n] = 0;
		}
	}
	close(pfd[0]);
	waitpid(pid, &st, 0);
	if (!n)
		snprintf(out, cap, "(no output)\n");
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
		char extra[32];
		int code = WIFEXITED(st) ? WEXITSTATUS(st) : 1;

		if (n && out[n - 1] != '\n' && n + 1 < cap)
			out[n++] = '\n';
		snprintf(extra, sizeof(extra), "exit %d\n", code);
		if (n + strlen(extra) < cap)
			strcpy(out + n, extra);
	}
}

static void clip(char *s, size_t n)
{
	if (strlen(s) <= n)
		return;
	memcpy(s + n, "\n… truncated\n", 16);
	s[n + 16] = 0;
}

static int agent_loop(struct args *a, struct msg *h, int *n)
{
	int step;
	char text[BODY_MAX];
	char cmd[LINE_MAX];
	char out[BODY_MAX];
	char fed[BODY_MAX];

	for (step = 0; step < MAX_STEPS; step++) {
		if (complete(a, h, *n, text, sizeof(text))) {
			hist_pop(h, n);
			return 1;
		}
		strip_think(text, out, sizeof(out));
		hist_push(h, n, "assistant", out);
		if (!extract_cmd(out, cmd, sizeof(cmd)))
			return 0;
		fprintf(stderr, "$ %s\n", cmd);
		if (!a->yes && !cmd_allowed(cmd) && !confirm()) {
			hist_push(h, n, "user", "Command skipped.");
			return 0;
		}
		run_shell(cmd, out, sizeof(out));
		fputs(out, stderr);
		if (!out[0] || out[strlen(out) - 1] != '\n')
			fputc('\n', stderr);
		clip(out, CMD_OUT_MAX);
		snprintf(fed, sizeof(fed), "Command output:\n%s", out);
		hist_push(h, n, "user", fed);
		fflush(stderr);
	}
	fprintf(stderr, "aimini: stop after %d commands\n", MAX_STEPS);
	return 0;
}

static int chat_once(struct args *a, struct msg *h, int *n)
{
	char text[BODY_MAX];

	if (complete(a, h, *n, text, sizeof(text))) {
		hist_pop(h, n);
		return 1;
	}
	hist_push(h, n, "assistant", text);
	return 0;
}

static void append_file(char *dst, size_t cap, const char *path, const char *header, size_t budget)
{
	FILE *f;
	size_t used, room, n;
	char *p;

	if (!dst || cap < 2)
		return;
	used = strlen(dst);
	if (used + 64 >= cap)
		return;
	f = fopen(path, "r");
	if (!f)
		return;
	p = dst + used;
	p += snprintf(p, cap - used, "\n## %s\n", header);
	used = (size_t)(p - dst);
	room = cap - 1 - used;
	if (room > budget)
		room = budget;
	n = fread(dst + used, 1, room, f);
	fclose(f);
	dst[used + n] = 0;
}

static void build_system_prompt(char *dst, size_t cap)
{
	time_t now;
	struct tm tm;
	char tbuf[64];

	dst[0] = 0;
	append_file(dst, cap, SOUL_PATH, "Identity", 1500);
	if (!dst[0])
		snprintf(dst, cap, "%s", AGENT_PROMPT_FALLBACK);
	append_file(dst, cap, USER_PATH, "User", 800);
	append_file(dst, cap, MEMORY_PATH, "Memory", MEMORY_MAX);
	now = time(NULL);
	localtime_r(&now, &tm);
	strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S %Z", &tm);
	{
		size_t used = strlen(dst);

		if (used + 80 < cap)
			snprintf(dst + used, cap - used, "\n## Time\n%s\n", tbuf);
	}
}

static int turn(struct args *a, struct msg *h, int *n, const char *user)
{
	if (a->agent && *n == 0) {
		char prompt[PROMPT_MAX];

		build_system_prompt(prompt, sizeof(prompt));
		hist_push(h, n, "system", prompt);
	}
	hist_push(h, n, "user", user);
	if (a->agent)
		return agent_loop(a, h, n);
	return chat_once(a, h, n);
}

static int repl(struct args *a)
{
	struct msg h[MAX_MESSAGES + 4];
	int n = 0;
	char line[LINE_MAX];
	int rc = 0;

	if (a->agent) {
		puts("       _       _      _ ");
		puts("  __ _(_)_ __ (_)_ _ (_)");
		puts(" / _` | | '  \\| | ' \\| |");
		puts(" \\__,_|_|_|_|_|_|_||_|_|\n\n");
	}

	for (;;) {
		fflush(stdout);
		fputs("aimini ➢ ", stderr);
		fflush(stderr);
		if (!read_line(line, sizeof(line))) {
			fputc('\n', stderr);
			break;
		}
		if (!line[0])
			continue;
		if (!strcmp(line, "exit") || !strcmp(line, "quit"))
			break;
		if (turn(a, h, &n, line))
			rc = 1;
	}
	hist_free(h, n);
	return rc;
}

int main(int argc, char **argv)
{
	struct args a;
	struct msg h[MAX_MESSAGES + 4];
	int n = 0;
	int rc;

	if (parse_args(argc, argv, &a))
		return 2;
	if (a.prompt) {
		rc = turn(&a, h, &n, a.prompt);
		hist_free(h, n);
		return rc ? 1 : 0;
	}
	return repl(&a);
}

# Collaborate with AI

Vim-like terminal editor. One binary, no config file. Needs a tty. C++17.

## Build

```sh
cd coai
make
./coai README.md
```

Splash: any key continues. In-editor help: `Space` `h`.

## Agent (`Space` `k`)

Default is local Qwen via llama-server. Host setup: [meta/manual.md](meta/manual.md).

| | Qwen (default) | Grok |
|---|---|---|
| `COAI_BACKEND` | unset | `grok` |
| `COAI_BASE_URL` | `http://127.0.0.1:9931/v1` | `https://api.x.ai/v1` |
| `COAI_MODEL` | `qwen4` | `grok-4.6` |
| auth | none | `XAI_API_KEY` / `COAI_API_KEY`, or `~/.grok/config.toml` |

```sh
./coai FILE                              # Qwen; llama-server already up
COAI_BACKEND=grok XAI_API_KEY=... ./coai FILE
```

Optional: `COAI_CTX`, `COAI_MAX_TOKENS`. Tools: `shell`, `read`, `write`, `str_replace`, `grep`. If `XAI_API_KEY` or `~/.grok/config.toml` is set, also `grok`: the local model can hand a too-hard / too-long / web task to cloud Grok; the reply comes back in the same panel.

New generated files go under `.ai-mini/` in the current directory. Edits to files that already exist stay on those paths.

`Enter` sends, `Esc` closes. Left / right (and Home / End) move in the prompt. New replies stay in view (PgUp / wheel to read back).

## Debug

Abort / SEGV restores the tty and prints a backtrace.

```sh
make debug          # -O0 -g
./coai -d FILE      # also log to coai.debug.log (or $COAI_DEBUG_LOG)
COAI_DEBUG=1 ./coai
```

## Keys

| | |
|---|---|
| `hjkl` arrows | move (preferred column; wrapped lines) |
| `i a I A o O` | insert |
| `Esc` | normal |
| `u` `Ctrl-r` | undo / redo |
| `.` | repeat last change (`3.` uses a new count) |
| `y c d p` | yank / change / delete / paste (vim register) |
| `~` | toggle case (selection, or char under cursor; `3~` count) |
| `Ctrl-c` `Ctrl-v` | system clipboard (OSC 52 over SSH) |
| `x` `dw` `diw` `cw` `ciw` `dd` `gc` | delete / change / comment |
| `>>` `<<` | indent / outdent (selection or count) |
| `gg` `G` `0` `$` `Ctrl-d` `Ctrl-u` | file / line / page |
| `10j` `3x` `5G` | counts |
| `/` `n` `N` `*` `#` | search this buffer (`*`/`#` word under cursor, all matches highlighted) |
| `Tab` | complete (popup if several hits) |
| `:` | `:w` `:q` `:q!` `:wq` `:e` `:bd` `:vs` `:qa` `:ls` `:42` `:$` `:google` `:linux` |
| `:%s/aaa/bbb/g` | replace this file (`p` = project). Preview, `y` / `n` |
| mouse | click, drag-select, wheel |

`Space` then (after 300 ms, a which-key card):

| | |
|---|---|
| `e` | file tree (`Enter` open, `t` tab, `s` split, `h` hex, `a` add, `m` rename, `d` delete) |
| `p` / `f` / `l` | find files / words in files / words in buffer |
| `g` / `b` / `o` | tag jump / tag back / outline |
| `j` | git diff (HEAD vs working tree) |
| `v` / `w` | vsplit / other pane |
| `t` | terminal (`$SHELL`) |
| `k` | agent |
| `h` | this help |

Line numbers always on. Soft wrap. Syntax: C / C++ / Rust / Markdown / Makefile. Tabs on row 0. Tomato: 45 min work, 5 min idle.

Clean buffers reload when the file changes on disk. Dirty ones keep your edits and show `file changed on disk`. `Space` `e` refreshes while the tree is open.

---

EVERYDAY'S A HUSTLE.

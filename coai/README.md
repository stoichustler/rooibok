# coai

Vim-like terminal editor with a Grok-style TUI and a popup agent.

No config files. One binary. Agent endpoint via env (`COAI_BASE_URL`, `COAI_API_KEY`, `COAI_MODEL`).

## Build

```sh
cd coai
make
./coai README.md
```

Needs a tty. C++17.

Startup always shows a **rooibok** art splash; any key continues.

## Debug

Abort / SEGV restores the tty (so the shell is usable) and prints a backtrace.

```sh
make debug          # -O0 -g, symbols in the backtrace
./coai -d FILE      # also log to coai.debug.log (or $COAI_DEBUG_LOG)
COAI_DEBUG=1 ./coai
```

## Keys (phase 0)

| Key | Action |
|-----|--------|
| `hjkl` / arrows | move (up/down keep the preferred column, like Vim) |
| (always on) | absolute line numbers in the left gutter |
| syntax | C / C++ / Rust / Markdown, plus a common highlighter for other files |
| footer | clock on the right; Grok-style running accent bar underneath (no shortcut hints) |
| mouse | click to move, drag to select, wheel to scroll |
| `i a I A o O` | insert |
| `Esc` | normal |
| `x` | delete char |
| `0 $` | line start / end |
| `Ctrl-d` / `Ctrl-u` | half page |
| `:` | one-line command popup (`:w` `:q` `:q!` `:wq` `:e file` `:w file`) |
| `:42` / `:$` | jump to line 42 / last line |
| `:%s/aaa/bbb/g` | replace in current file — preview, `y` apply / `n` abort |
| `:%s/aaa/bbb/p` | same across project files (`g` = all hits on a line) |
| `Space` `E` | neo-tree-style file tree (guides, icons, current-file marker). `j`/`k` move, `Enter` open. `a` add (`name/` for a dir). `m` rename. `y r` / `y a` yank. Mouse: click, wheel, drag pan |
| `Space` `p` | find files by path (fuzzy). Query + file list + preview. Arrows/`Ctrl-n`/`Ctrl-p` move, `Enter` open, `Esc` close |
| `Space` `f` | find words in files. Same three popups; list is `path:line` hits. `Enter` jumps to the match |
| `Space` `l` | find all matches of the query in the current buffer. Same popups; `Enter` jumps to the line |
| `Space` `t` | built-in terminal popup (`$SHELL`). Native mouse copy/paste. PgUp/PgDn scroll. Type `exit` to close |
| `Space` `k` | agent: respond + prompt on the right. `Enter` send, `Esc` close. Mouse-drag in respond copies (no toast) |

Agent talks to Grok. Defaults: `https://api.x.ai/v1`, model `grok-4.6`. Auth: `XAI_API_KEY` / `COAI_API_KEY`, or `~/.grok/config.toml`. Override with `COAI_BASE_URL` / `COAI_MODEL`.

## Checklist

- [x] phase 0: open / insert / save / quit on GrokNight canvas
- [ ] VIM alike workspace
  - [ ] worktree (cwd file tree)
  - [ ] quick motion
  - [ ] GrokNight chrome (padding, accent, footer) — started
  - [ ] all built into one, with no config files
- [x] popup agent window (`Space` `k`)

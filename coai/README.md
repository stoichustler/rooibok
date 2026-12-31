# Collabrate with AI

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
| `hjkl` / arrows | move (up/down keep the preferred column, like Vim; wrapped visual lines) |
| wrap | soft wrap at the window, word breaks, hanging indent. Markdown: lists/quotes/headings hang; CJK wraps per character; fences stay code |
| (always on) | absolute line numbers in the left gutter |
| syntax | C / C++ / Rust / Markdown, plus a common highlighter for other files. C/C++/Rust: Enter indents after `{([`, pairs `()[]{}""`, `gc` comments the line or selection |
| footer | nerd-font mode/file icons; indent (`Tab-8` / `Space-2` / `Space-4`); git branch + dirty `●`; clock + RSS on the right; Grok-style running accent bar underneath |
| mouse | click to move, drag to select, wheel to scroll |
| `Ctrl-c` / `Ctrl-v` | copy / paste selection: OSC 52 over SSH, local clipboard on the host. Same path as Space+E yank |
| `y` / `c` / `d` / `p` | yank / change / delete / paste selection in the vim register (not the system clipboard) |
| `u` / `Ctrl-r` | undo / redo (stack, not one step) |
| `Tab` (insert) | complete from keywords + words in the buffer; else indent |
| gutter | Zed-style git stripe: green add, amber change, red delete |
| `i a I A o O` | insert |
| `Esc` | normal |
| `x` | delete char |
| `0 $` | line start / end |
| `gg` / `G` | top / bottom of file (Vim). `Space` `g` is still tags |
| `/` `n` `N` | search in the current buffer (case-sensitive), next, previous |
| `Space` `h` | short coai manual (`Esc` / `q` close). `:ls` is still the buffer list |
| tabs | open files as a bar on row 0. Click a tab to switch. Dirty files show `·` |
| tomato | top-right: 45 min work, then 5 min idle; icon + mm:ss + 8-cell track |
| `:bd` / `:bd!` | close current buffer (keep others). `!` discards dirty |
| `:vs` / `Space` `v` | vertical split of the current file. `Space` `w` other pane |
| `:q` / `:q!` | close this split, else this tab; last tab quits. `!` discards dirty |
| `:qa` / `:qa!` | quit all splits and tabs |
| `Space` `o` | outline (ctags symbols in this file). MATCHES + PREVIEW |
| `Tab` (insert, several hits) | COMPLETE popup; `Enter` inserts, `Esc` cancel |
| `10j` `3x` `5G` | counts on motions / `x` / `G` |
| `dw` `diw` `cw` `ciw` `dd` | word / inner-word / line operators |
| `Ctrl-d` / `Ctrl-u` | half page |
| `:` | one-line command popup (`:w` `:q` `:q!` `:wq` `:e file` `:w file` `:google` `:linux`) |
| indent | auto from the file (Zed-style). A modeline can override. `.editorconfig` only if the file has no indent. Shown in the footer. `:google` / `:linux` override (does not rewrite the file) |
| `:42` / `:$` | jump to line 42 / last line |
| `:%s/aaa/bbb/g` | replace in current file — preview, `y` apply / `n` abort |
| `:%s/aaa/bbb/p` | same across project files (`g` = all hits on a line) |
| `Space` `E` | file tree. `Enter`/double-click open as text, `t` tab, `s` split, `h` hex (xxd). `a` add / `m` rename on the row. `y r` / `y a` yank |
| `Space` `p` | find files by path (fuzzy). Query + file list + preview. Arrows/`Ctrl-n`/`Ctrl-p` move, `Enter` open, `Esc` close |
| `Space` `f` | find words in files (case-sensitive). List is `path:line`. `Enter` jumps to the match |
| `Space` `l` | find in the current buffer (case-sensitive). `Enter` jumps to the line |
| `Space` `t` | built-in terminal popup (`$SHELL`). Top/bottom rails. Drag copies inner text. `Ctrl-c` same. `Ctrl-v` paste. PgUp/PgDn scroll. Type `exit` to close |
| `Space` | after 300ms, a which-key card of the Space map (no dim). Follow-up key still fires immediately |
| `Space` `k` | agent: respond + prompt on the right. Markdown in respond; user turns as chips; busy caret while streaming. `Enter` send, `Esc` close. Mouse-drag in respond copies (no toast) |
| `Space` `j` | Gerrit-style git diff: file list + original (HEAD) vs modified. Intra-line on a 1:1 change. `j`/`k` scroll, `n`/`p` next/prev file, `Enter` open, `Esc` close |
| `Space` `g` | ctags jump to definition. One hit jumps; several open MATCHES + PREVIEW (`Enter` jump, `Esc` close) |
| `Space` `b` | jump back (tag stack) |

Agent talks to Grok. Defaults: `https://api.x.ai/v1`, model `grok-4.6`. Auth: `XAI_API_KEY` / `COAI_API_KEY`, or `~/.grok/config.toml`. Override with `COAI_BASE_URL` / `COAI_MODEL`.

---

EVERYDAY'S A HUSTLE
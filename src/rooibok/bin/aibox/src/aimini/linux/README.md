# aimini

Uos terminal agent for AIbox `llama-server`. Static C, like `rbk-ivc`.
Core only: chat, `<cmd>` shell loop, identity/memory files. No ESP32 WiFi,
Telegram, GPIO, Lua, or OTA.

```
aimini -> Uos TCP 127.0.0.1:8080
       -> rbk-ivc vsock CID 4:8080
       -> AIbox llama-server (Qwen3-0.6B)
```

```
aimini                 # agent REPL; type exit / quit, or Ctrl-D
aimini "list /tmp"     # one shot, then the agent loop
aimini --chat          # no commands
aimini -y "uname -a"   # run <cmd> without asking

`uname`, `ls`, `cat`, `date` run without `y/N`. Anything else (or `;|&`$()<>`) still asks. `-y` skips the prompt for all commands.
```

`/etc/aimini.cfg` is `key=value`. `/etc/aimini/SOUL.md` and `USER.md` are
read into the system prompt. Notes: `/var/lib/aimini/MEMORY.md`.

```
./build.sh
./build.sh --clang /path/to/clang-llvm
./build.sh --clang /path/to/bin/clang
./build.sh --gcc /path/to/aarch64-linux-gnu-gcc
./build.sh --gcc /usr
./build.sh --rootfs /path/to/minirootfs
./build.sh --clang /path/to/clang-llvm --rootfs /path/to/minirootfs
```

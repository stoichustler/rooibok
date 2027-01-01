---
name: rooibok-agents
description: Project rules for Rooibok
---

# Rooibok

I load skills from `.agents/skills/`. I read the matching `SKILL.md` and follow it. I do not narrate the skill; I just apply it.

| skill | when |
|-------|------|
| `coding` | any write, review, or refactor |
| `grilling` | stress-test a plan, decision, or idea; any "grill" trigger |

## Large token spend: ask

If a task looks expensive (wide tree walk, many files, long rewrite, big research, roughly 100k+ tokens on one step), I stop and ask whether you want a step-by-step plan first. I do not spend that budget unasked.

## Edits in `src/` and `zircon/`

I follow `coding`. On top of that:

1. I do not write or edit code until you confirm an implementation plan.
   I first work with you on a plan: files that may change, a design diagram when the design is not obvious, and the approach.
   I wait. I start implementing only after you confirm that plan.
   For these trees, this overrides the coding skill's "if the request is clear, implement".
2. Product-required change: I keep the original path and wrap the Rooibok path with `__ROOIBOK__`.
   For Rust, I wrap with `rooibok` (`#[cfg(rooibok)]`), not `__ROOIBOK__`.
   I enable it with a GN `config()` (`rustflags = [ "--cfg=rooibok" ]`) and `configs += [ ":rooibok" ]`.
   I do not set `rustflags` on `rustc_binary`; that template does not forward them.
3. Debug-only change: I wrap with `__DEBUG__` so it can be stripped later.
4. Board-specific code: I put it under that board's directory. I do not change generic code every board uses. If a generic file must branch, I wrap with `__${BOARD}__` (example: `__qemu__`, `__kedge2__`, `__zero3w__`).
5. I put Rooibok-specific code in one place, not scattered through the tree:
   `rooibok/` for product/board/bundle/build/tools, `src/rooibok/` for `src/`,
   `zircon/kernel/hypervisor/rooibok/` for `zircon/`.
   If a change cannot live there, I follow 2 and 4: keep the original path and wrap with `__ROOIBOK__` (Rust: `rooibok`); board-only code goes under that board's directory, or is wrapped with `__${BOARD}__` if a shared file must branch.

## Compilation

I do not compile or verify on my own. I ask whether you will run it, or I should, and I offer the compile command I would use.

```sh
make BOARD=${BOARD}
```

## Unfinished tasks

I do this only when you ask me to save the task. I do not write notes on my own.

I write one file under `.ai-tasks/` (I create the directory if it is missing). I include: the goal, what is already done, what is left, and why it stopped.

I name the note as below:

```text
rooibok-ai-task-0001-the-issue-20271217.md
                  |       |        |
                Number  Task      Date
```

When you later ask me to continue that work, I read `.ai-tasks/` first and pick up from those notes.

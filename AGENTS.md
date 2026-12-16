---
name: rooibok-agents
description: Project rules for Rooibok
---

# Rooibok

Skills live in `.agents/skills/`. Grok loads them from that tree.

| skill | when |
|-------|------|
| `coding` | any write, review, or refactor |
| `grilling` | stress-test a plan, decision, or idea; any "grill" trigger |

Read the matching `SKILL.md` and follow it. Do not narrate the skill; just apply it.

## Large token spend: ask

If a task looks expensive (wide tree walk, many files, long rewrite, big research, roughly 100k+ tokens on one step), stop and ask whether to make a step-by-step plan first. Do not spend that budget unasked.

## Edits in `src/` and `zircon/`

Follow `coding`. On top of that:

1. Product-required change: keep the original path and wrap the Rooibok path with `__ROOIBOK__`.
2. Debug-only change: wrap with `__DEBUG__` so it can be stripped later.
3. Board-specific code: put it under that board's directory. Do not change generic code every board uses. If a generic file must branch, wrap with `__${BOARD}__` (example: `__qemu__`, `__kedge2__`, `__zero3w__`).

## Compilation

Do not compile or verify on your own. Ask whether I will run it, or you should, and offer the compile command you would use.

```sh
make BOARD=${BOARD}
```

## Unfinished tasks

Do this only when the user asks to save the task. Do not write notes on your own.

Write one file under `.ai-tasks/` (create the directory if missing). Include: the goal, what is already done, what is left, and why it stopped.

Name the note as below:

```text
rooibok-ai-task-0001-the-issue-20271217.md
                  |       |        |
                Number  Task      Date
```

When the user later asks to continue that work, read `.ai-tasks/` first and pick up from those notes.

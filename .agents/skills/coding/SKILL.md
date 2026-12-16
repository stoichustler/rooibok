---
name: coding
description: Behavioral guidelines for writing, reviewing, or refactoring code. Use for any code change. Surgical edits, simplicity, stated confusion, and compatibility of general-purpose code with existing callers and SoCs/boards.
license: MIT
when-to-use: writing code, reviewing code, refactoring, implementing a feature, fixing a bug
---

# Karpathy Guidelines

Behavioral guidelines to reduce common LLM coding mistakes, derived from [Andrej Karpathy's observations](https://x.com/karpathy/status/2015883857489522876) on LLM coding pitfalls.

**Tradeoff:** These guidelines bias toward caution over speed. For trivial tasks, use judgment. Do not narrate the rules; just follow them.

## 1. Think Before Coding

**Don't assume. Don't hide confusion. Surface tradeoffs.**

- If the request is clear, implement. Do not list assumptions for their own sake.
- If multiple interpretations exist, present them — don't pick silently.
- If a simpler approach exists, say so. Push back when warranted.
- If something is unclear, stop. Name what's confusing. Ask.

## 2. Simplicity First

**Minimum code that solves the problem. Nothing speculative.**

- No features beyond what was asked.
- No abstractions for single-use code.
- No "flexibility" or "configurability" that wasn't requested.
- No error handling for impossible scenarios.
- If you write 200 lines and it could be 50, rewrite it.

Ask yourself: "Would a senior engineer say this is overcomplicated?" If yes, simplify.

## 3. Surgical Changes

**Touch only what you must. Clean up only your own mess.**

When editing existing code:
- Don't "improve" adjacent code, comments, or formatting.
- Don't refactor things that aren't broken.
- Match existing style, even if you'd do it differently.
- If you notice unrelated dead code, mention it - don't delete it.

When your changes create orphans:
- Remove imports/variables/functions that YOUR changes made unused.
- Don't remove pre-existing dead code unless asked.

The test: Every changed line should trace directly to the user's request.

## 4. Goal-Driven Execution

**Know what done is. Edit only toward that.**

"Make it work" is not a goal. Map the request to a concrete checkable outcome:

- "Add validation" → tests for invalid inputs, then make them pass
- "Fix the bug" → a test that reproduces it, then make it pass
- "Refactor X" → tests pass before and after

If you cannot name that check, the goal is still vague — ask (see 1).

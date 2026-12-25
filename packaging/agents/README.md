# Agent packs

What to put in an agent's configuration so it actually calls ulsp. Data only: `ulsp install`
writes its own shorter version of these into a client's config, or copy them by hand. Nothing
here runs at build time, and nothing here spawns anything but `ulsp` itself.

Every tool and verb named in these files is checked against the real registry and CLI
by the engine_agent_packs_test suite (`tests/engine/cli/agent_packs_test.cpp`): a rename that
leaves a pack pointing at a dead name fails the build.

| Pack                           | Files                                                                         | What it does                                                                                                                                      |
| ------------------------------ | ----------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------- |
| [`claude-code/`](claude-code/) | `CLAUDE.md` snippet · `mcp.json` (`.mcp.json`) · `hooks.json` (settings.json) | MCP server; instructions; a **PreToolUse hook on Grep/Glob** that names the indexed definitions of the pattern's words and the one `explore` call |
| [`codex/`](codex/)             | `AGENTS.md` snippet · `config.toml` (`~/.codex/config.toml`)                  | MCP server; instructions                                                                                                                          |
| [`dz/`](dz/)                   | `README.md`                                                                   | the dz contract (slice 26): server command, the one tool dz calls, the verbs its runner uses                                                      |

## The hook (`ulsp hook pre-tool-use`)

Claude Code runs it before every Grep and Glob with the event JSON on stdin. When the
pattern's identifier-shaped words name symbols the workspace index defines, it prints
them (kind, name, `path:line`, `#handle`) and the `explore` call that returns their
source, callers and tests, as non-blocking `additionalContext`. Otherwise it prints
nothing. The Grep always runs.

- **Fails open, always exit 0.** Nothing to say — not Grep/Glob, no identifier words, no
  index at or above the searched path, no matching definition — is no output at all. A
  problem — a malformed or oversized (> 1 MiB) event, an unusable index, a usage error —
  is one `ulsp hook:` line on stderr and no stdout. It never exits 2 (Claude Code reads
  exit 2 as "block this call") and never sets a permission decision.
- **The right index.** The search's own `path` (relative to the event's `cwd`) picks the
  workspace, else the `cwd`: the one it is in, as
  [every command](../../docs/engine/cli.md#which-repository) finds it. Below that root,
  the suggested shell call carries `--root` and the MCP tool (which serves its own
  workspace) is not suggested; a root that cannot be shown safely gets no call.
- **Index text is data.** Names and paths print as quoted, escaped values under a line
  saying so; control bytes print as `?`, so a name cannot add a line of its own.
- **Fast.** Answers from the last checkpoint without walking the disk. Target p99
  300 ms; measured by `bun run bench/evals/run.ts` (the `hook` column,
  [docs/engine/evals.md](../../docs/engine/evals.md)). The `timeout` in `hooks.json` is a
  backstop, in seconds.
- **Words, not regexes.** Escapes, character classes, group flags, quantifiers and a
  few keywords (`def`, `function`, …) are skipped; a glob contributes its file-name
  words minus the extension. At most three words, three definitions each.

## Install

For everyone who works on a repository: `ulsp install --project` writes
[`claude-code/mcp.json`](claude-code/mcp.json) into its `.mcp.json`, to commit. It starts the ulsp a
person has and fetches one for who has none
([distribution.md](../../docs/engine/distribution.md#for-everyone-who-works-on-your-repository)).

For yourself, `ulsp install --client claude --hooks` writes the MCP server, the instructions block and
the PreToolUse hook into the user configuration (`~/.claude.json`, `~/.claude/CLAUDE.md`,
`~/.claude/settings.json`); `--dry-run` prints the diff first, and
`ulsp uninstall --client claude` takes all three out again byte for byte. The hook is added only when
`hooks.PreToolUse` does not exist yet (install refuses rather than rewrite a list you
own; add `claude-code/hooks.json`'s entry by hand then), and uninstall removes it only
while it is still exactly what install wrote. Codex: `ulsp install --client codex`.

By hand instead:

```sh
# The MCP server indexes at its first question. A shell command does not: without an index it
# exits 3. `ulsp init` builds one now, for both.
ulsp init
# Claude Code: merge claude-code/mcp.json into .mcp.json, claude-code/hooks.json into
#   .claude/settings.json, append claude-code/CLAUDE.md to CLAUDE.md
# Codex: append codex/config.toml to ~/.codex/config.toml, codex/AGENTS.md to AGENTS.md
```

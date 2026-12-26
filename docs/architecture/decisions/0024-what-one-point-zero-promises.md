# 0024 — 1.0 promises structure, not prose, and says so in one place

**Status:** Accepted
**Date:** 2026-12-22

## Context

- Agent configurations, CI scripts, editor settings and third-party plugins pin names:
  MCP tools and arguments, CLI verbs and flags, exit codes, JSON fields, environment
  variables, schema keys. Each becomes a promise the day 1.0 ships, meant or not.
- What the engine knows still moves. Ranking, wording, facts and the cache change with
  most releases, and answers get better by it.
- Until now the promise was spread over [ADR 0009](0009-symbol-key-and-wire-identity.md),
  [0012](0012-agent-surface-mcp-tools.md), [0014](0014-engine-cache-location-and-index-marker.md)
  and [releasing.md](../../engine/releasing.md), and nothing said what was _not_ promised.
- 0.x may break names in a minor release. 1.0 is the last cheap moment to fix one.

## Decision

[stability.md](../../engine/stability.md) is the contract. This ADR records why it is drawn
where it is.

1. **Structure is stable, prose is not.** Stable: MCP tool names, argument names, defaults and
   the frame keys of an answer; the layout of `explore`; CLI verbs, flags, exit codes and
   `--json` fields; LSP capabilities and the `ulsp/*` methods; config keys and environment
   variables; the `.ulsp/index.json` marker; the plugin manifest and the Tier 1 and 2 schema
   keys. Not stable: the wording of a summary, the order of results, plain CLI text (except
   `--version`, `sync` and `affected`, which scripts read), the cache, the daemon handshake
   (since [0015's amendment](0015-lazy-workspaces-and-cross-process-sharing.md#amendment-2026-12-25-an-mcp-session-outlives-its-daemon),
   all but what carries an open session over an update).
2. **`--json` is the script contract of the CLI.** Its plain text is for people and need not
   equal MCP's text. This amends ADR 0012's "same text" rule.
3. **Symbol kinds are fixed before 1.0**, because a kind is part of the symbol key and so of
   every `#handle` somebody stored ([ADR 0025](README.md)).
4. **The fourteen tool names and `projectPath` stay.** "Include what is not proven" is
   `allow_heuristic` in every tool and verb. `symbol` loses its duplicate `name` argument.
5. **The plugin API has a stable core and a provisional part.** Provisional: `types`,
   `receivers`, `queries.folds`, `queries.outline` and the route captures; the schema marks
   them and `ulsp plugin check` names those a plugin uses. `engine = ">=M.N"` means minor N or
   later of major M, never another major. Keys nothing read left the schema.
6. **One set of tier names**: `syntax`, `structure`, `semantics`, `relationships`, in the CLI,
   MCP, LSP and the docs.
7. **A duration has a unit** (`500ms`, `8s`, `1h`, `7d`) in every config key and variable.
8. **The latest minor is supported.** A replaced name keeps working, with a warning, until the
   next major. A cache rebuilt after an upgrade is not a breaking change.
9. **The diagnostics claimed are those served**: syntax, arity, unknown member.
10. **graph-lite stays 0.x** ([spec §4](../../spec.md)). ulsp 1.0 does not freeze its header or
    its format.
11. **The values of `status` may grow.** A client takes one it does not know as `partial`:
    there is an answer to read, and it may not be the whole one. A closed list would make the
    next distinction a major version, or hide it in a summary nobody may parse.

## Consequences

- A breaking change to anything in stability.md is a major version, a `!` commit with a
  `BREAKING CHANGE:` footer, a line in the migration table and a changed golden.
- An answer can improve in a patch release: better ranking, clearer words, one more certain
  edge. Whoever parses prose finds out.
- A plugin on the provisional part is checked again after each minor release. Its author is
  told so by `ulsp plugin check`, not by a user.
- A plugin written for 0.x is refused by 1.0, with the reason and the fix.
- 1.0 no longer waits for developerz.ai to have cut over, as the release runbook used to say. The
  cutover needs names that stay; it does not test whether they do.

## Alternatives rejected

- **Freeze all text.** A corrected typo would be a major version, and agents read meaning,
  not bytes.
- **Add the missing symbol kinds later, as "additive".** It changes the handles of every
  symbol that gets one: agents hold those, and history is keyed by them.
- **Rename `projectPath` to `project_path`** to match the other arguments. Clients pass the
  present name; consistency is not worth breaking each of them.
- **Print the same text from the CLI and MCP.** A terminal and an agent read differently, and
  keeping them equal made each worse. Scripts have `--json`.
- **Freeze the whole plugin schema.** Four commits changed `types` in the week before this was
  written; frozen, it would stop at the languages that have it now.
- **Leave the plugin API out of 1.0 altogether.** File matching, queries and import resolution
  had stopped moving, and a plugin author needs something to build on.
- **Keep `engine = ">=0.7"` loading on every later version.** The first key that changes
  meaning would then break each such plugin without a word.
- **Keep the keys nothing reads, marked "validated only".** A promise that costs every author
  work and gives nothing back, and the day one is read, old values start to matter.
- **Support every minor, or the last two.** There is no backport branch and no CI for one: it
  would be broken quietly. The binary updates and rolls back in one command.
- **Remove a replaced name in a minor.** Agent configurations pin names and nobody reads them
  until they fail.
- **Ship a type-mismatch checker to match the word "diagnostics".** A false error breaks
  "degrade to unknown, never to wrong". The word was changed instead.

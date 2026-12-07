# 14 — Batch CLI (`ulsp`)

> Part of [overview.md](overview.md). Depends on: 12, 13. Blocks: 22, 24, 26.
> Owner agent: `engine-dev`. Area: `cli/`, `engine/src/cli/`, `tests/engine/cli/`, `docs/engine/cli.md`.

## Why

Spec §6.2 headless batch mode. dz drives `init` / `sync` / `--version` /
`serve --mcp` by exit code (`developerz.ai apps/runner/src/codegraph-index.ts`).
Subagents often don't inherit MCP servers, so the CLI needs full parity with MCP
(research.md, agent-UX).

## Commands (one binary; `cli/` is wiring only, logic in `engine/src/cli/`)

| Command                                                                  | Behaviour                                                                                                            |
| ------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------- |
| `ulsp --version`                                                         | Bare `X.Y.Z` on line 1, exit 0 (dz contract #9)                                                                      |
| `ulsp init [path]`                                                       | Builds from nothing; repairs a half-made index; exit code is the verdict                                             |
| `ulsp sync [path]`                                                       | Incremental. Prints `changed N files`. A no-op takes ≤ 200 ms                                                        |
| `ulsp index [path] --rebuild`                                            | Forced full rebuild (explicit, never implied)                                                                        |
| `ulsp status [path] [--json] [--strict]`                                 | `--strict` exits 1 unless the index is complete and fresh (CI use)                                                   |
| `ulsp serve --mcp [--no-daemon]`                                         | stdio MCP. `--no-daemon` = runner mode (ADR 0013): exits on stdin EOF or parent death, zero egress, no `$HOME` state |
| `ulsp serve --lsp`                                                       | stdio LSP (editors normally go through the shim in 16)                                                               |
| `ulsp explore / search / symbol / relations / impact / path / map / sg`  | Same engine call and same text as the MCP tool; `--json` gives a stable envelope `{status, summary, data, next}`     |
| `ulsp affected [files… \| --stdin \| --diff <file> \| --git-range A..B]` | Affected tests, one path per line (CI test selection)                                                                |
| `ulsp cycles [path]`                                                     | Exit 1 on import cycles (CI gate for users)                                                                          |
| `ulsp check-layers`                                                      | Exit 1 on declared layer-rule violations (21)                                                                        |
| `ulsp index snapshot <dir>`                                              | Consistent copy under a live writer (12)                                                                             |
| `ulsp settle [--timeout]`                                                | Block until the daemon is idle for this root                                                                         |
| `ulsp doctor`                                                            | One row per thing that can drift: watch limits, cache dir perms, grammar ABI, daemon version, plugin pins            |
| `ulsp install [--client claude\|codex\|cursor\|…] [--dry-run]`           | Writes MCP config plus agent instructions (21)                                                                       |
| `ulsp bench <corpus>`                                                    | Same harness as 23, for users                                                                                        |

Argument parsing is our own small table-driven parser (no dependency). Errors name
the flag and the fix. Exit codes are documented and tested: 0 ok, 1 verdict-false,
2 usage, 3 index unusable, 4 internal.

## Tests

- Golden stdout per command on the fixture repo; `--json` envelopes schema-checked.
- Exit-code table test.
- `serve --mcp --no-daemon`: closing stdin exits within 100 ms; killing the parent exits (Linux `PR_SET_PDEATHSIG`, macOS kqueue `NOTE_EXIT`, Windows job object).
- `init` on a deliberately half-written index dir repairs it.

## Done when

- Every dz-required verb behaves per the contract in [26](26-dz-cutover.md); `docs/engine/cli.md` documents every command, and the doc examples replay in CI.

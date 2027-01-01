# Architecture decision records

One file per decision that has consequences someone will otherwise re-litigate.
Numbered, dated, never deleted — a superseded ADR gets a `Superseded by` line, so
the reasoning survives the reversal.

| #                                                             | Decision                                                                                               | Status   |
| ------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------ | -------- |
| [0001](0001-record-architecture-decisions.md)                 | Record architecture decisions                                                                          | Accepted |
| [0002](0002-graph-lite-lives-here-under-mit.md)               | graph-lite develops in this repo, under its own license and version                                    | Accepted |
| [0003](0003-no-external-language-servers.md)                  | No external language-server processes, ever                                                            | Accepted |
| [0004](0004-graph-lite-c-abi.md)                              | graph-lite's embedding surface is a stable C ABI                                                       | Accepted |
| [0005](0005-language-tiers-deep-and-breadth.md)               | Languages ship at two depths: deep and breadth. The names are now the tiers of 0024                    | Accepted |
| [0006](0006-graph-lite-csr-base-delta-overlay.md)             | graph-lite storage is a frozen CSR base plus a delta overlay                                           | Accepted |
| [0007](0007-graph-lite-format-v2.md)                          | graph-lite format v2 replaces v1; v1 is refused, not migrated                                          | Accepted |
| [0008](0008-graph-lite-thread-contract-snapshot-batch.md)     | graph-lite thread contract: read-only snapshots, off-graph batches, thread-safe reservation            | Accepted |
| [0009](0009-symbol-key-and-wire-identity.md)                  | Symbol key has no range; graph ids never leave the process                                             | Accepted |
| [0010](0010-uncertain-resolution-candidate-edges.md)          | An uncertain resolution is a `*_candidate` edge, never a certain one                                   | Accepted |
| [0011](0011-vendored-dependency-set.md)                       | A fixed, vendored, pinned dependency set behind a license allowlist                                    | Accepted |
| [0012](0012-agent-surface-mcp-tools.md)                       | The agent surface: fourteen MCP tools, `explore` text compatible with codegraph                        | Accepted |
| [0013](0013-process-modes-daemon-and-runner.md)               | Two process modes: shared per-user daemon, and `--no-daemon` runner mode                               | Accepted |
| [0014](0014-engine-cache-location-and-index-marker.md)        | Engine cache lives outside the repo; `.ulsp/index.json` is the in-repo contract                        | Accepted |
| [0015](0015-lazy-workspaces-and-cross-process-sharing.md)     | Lazy on-demand workspaces; one cache writer per root; federation by package                            | Accepted |
| [0016](0016-distribution-and-explicit-self-update.md)         | Distribution channels; updating is an explicit, verified command; serving never networks               | Accepted |
| [0017](0017-git-history-as-piped-text.md)                     | Git history and profiles come in as piped text; no git reader in the engine                            | Accepted |
| [0018](0018-plugins-from-forge-archives-pinned-by-content.md) | Community plugins are fetched as forge archives by an explicit command, pinned by commit and content   | Accepted |
| [0019](0019-no-partial-scope-paths.md)                        | Resolution stays eager and name-tracked; stack-graphs partial paths are not built                      | Proposed |
| [0020](0020-one-cpp-function-several-declarations.md)         | A C/C++ definition has a `defines` edge to each declaration of it; queries merge them                  | Accepted |
| [0021](0021-official-plugins-load-on-first-use.md)            | An official plugin loads on first use; the build writes down what is needed before                     | Accepted |
| [0022](0022-a-route-is-a-definition.md)                       | A route is a definition of kind `route`, captured by `facts.scm` alone; the `frameworks` table is gone | Accepted |
| [0023](0023-per-workspace-fair-queueing.md)                   | Interactive requests queue per workspace; FIFO within one, no priorities                               | Accepted |
| [0024](0024-what-one-point-zero-promises.md)                  | 1.0 promises structure, not prose; stability.md is the contract                                        | Accepted |
| [0025](0025-one-closed-vocabulary-of-kinds.md)                | One closed vocabulary of kinds, an idea each and never a keyword; qualified names as the language does | Accepted |
| [0026](0026-rust-crates-are-read-from-cargo-toml.md)          | A Rust crate is what `Cargo.toml` says, read as data; what cargo would evaluate stays a candidate      | Accepted |
| [0028](0028-a-zero-is-checked-against-the-text.md)            | "0 callers" and a rename are checked against the text: what no edge explains is listed, and refuses    | Accepted |
| [0029](0029-macros-before-a-declaration-are-blanked.md)       | The parser reads spaces for the macros in front of a C or C++ declaration; offsets stay the file's     | Accepted |
| [0031](0031-what-git-tracks-outranks-a-name.md)               | What git tracks is indexed whatever its directory is called; what a name leaves out is reported        | Accepted |
| [0032](0032-whole-index-work-behind-answers.md)               | Work on the whole index runs before a request asks or after its answer, never in front of one          | Accepted |
| [0033](0033-ulsp-keeps-itself-up-to-date.md)                  | An install that owns its binary updates itself once a day, in a process of its own; amends 0016        | Accepted |
| [0034](0034-a-change-starts-from-what-was-saved.md)           | A change is taken in from what was saved, read where it comes by it; a question takes it in first      | Accepted |
| [0035](0035-a-definition-resolves-again-not-its-file.md)      | What resolves again is the definition that asked, not its file                                         | Proposed |
| [0036](0036-a-move-is-a-rename-of-a-path.md)                  | A move of a file is a `rename` of its path, planned over two layouts                                   |
| [0037](0037-the-compilers-profile-is-in-the-tree.md)          | The profile that the compiler gets for the release binary is in the tree                               |

## When to write one

- A choice with a **named alternative** you are rejecting.
- A **one-way door**: a stored data shape, a public contract, an id scheme.
- Something an agent will otherwise propose again next month, because the reason
  it was rejected is not in the code.

Not for: anything the code already says plainly, or a preference with no
consequence.

## Shape

```markdown
# NNNN — <decision, as a statement>

**Status:** Proposed | Accepted | Superseded by [NNNN](...)
**Date:** YYYY-MM-DD

## Context

What is true that forces a choice. Facts, not narrative.

## Decision

What we will do. Present tense, unambiguous.

## Consequences

What this makes easy, what it makes hard, what it forecloses.

## Alternatives rejected

Each with the reason. An alternative with no stated reason comes back.
```

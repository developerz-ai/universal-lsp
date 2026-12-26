# engine/

The LSP daemon core: transport, session and workspace management, worker pools,
the scheduler, the filesystem-watch pipeline, Lua embedding, and the MCP
front-end. Depends on graph-lite; graph-lite never depends back.

> As of 2026-12: these documents are both the design and the contract the code is
> held to. Build phases in [`../spec.md`](../spec.md) §14; execution plan in
> `docs/plans/2026/12/07/101-finish-engine-replace-codegraph/overview.md`.

| Doc                                                      | Read before                                               |
| -------------------------------------------------------- | --------------------------------------------------------- |
| [position-encoding.md](position-encoding.md)             | touching offsets, ranges, or anything that indexes text   |
| [filesystem-changes.md](filesystem-changes.md)           | the watcher, debounce, or reindex scheduling              |
| [config.md](config.md)                                   | every setting: `ulsp.toml` and the environment variables  |
| [daemon.md](daemon.md)                                   | the process model, the shim, session multiplexing         |
| [lsp.md](lsp.md)                                         | the LSP front-end: methods, tiers, editor setup           |
| [mcp.md](mcp.md)                                         | the MCP front-end: protocol versions, lifecycle, tools    |
| [concurrency.md](concurrency.md)                         | adding a thread, a queue, or shared state                 |
| [performance.md](performance.md)                         | claiming a speed or memory number, or adding a bench      |
| [cache.md](cache.md)                                     | the engine cache, checkpoints, warm start, overlays       |
| [cli.md](cli.md)                                         | the `ulsp` commands, their flags and exit codes           |
| [cli-json.md](cli-json.md)                               | what each command answers with `--json`, field by field   |
| [crash-reports.md](crash-reports.md)                     | a crash file, `ulsp report`, or reading a user's crash    |
| [qa.md](qa.md)                                           | `bin/qa`: smoke, MCP sessions, differential, soak         |
| [real-projects.md](real-projects.md)                     | what ulsp gets right and wrong on Rails, Django, Bun, ... |
| [scip-samples.md](scip-samples.md)                       | what SCIP is silent on in C++: read by hand, how to draw  |
| [evals.md](evals.md)                                     | claiming an agent wins tokens or calls with ulsp          |
| [releasing.md](releasing.md)                             | cutting a release, or touching `docker/` or its workflows |
| [stability.md](stability.md)                             | changing a public name, or building on one: the contract  |
| [distribution.md](distribution.md)                       | install channels, `ulsp install`, `ulsp update`           |
| [dz-cutover.md](dz-cutover.md)                           | changing anything developerz.ai relies on (dz contract)   |
| [compared-with-codegraph.md](compared-with-codegraph.md) | claiming anything about CodeGraph's speed or answers      |
| [coming-from-codegraph.md](coming-from-codegraph.md)     | moving a repository from CodeGraph                        |

## Shape

```
I/O thread          transport decode/encode ONLY — no parsing, no analysis
  │
  ├─ interactive pool   requests and open documents. Latency budget. Queued
  │                     per workspace, which take turns (ADR 0023); one
  │                     document's messages run one at a time, in order.
  └─ background pool    whole-workspace indexing. Lower priority. Cancellable,
                        and superseded the moment its file becomes interactive.
```

Pool sizing is tuned around CPU cost — parsing, scope resolution, type solving —
because there are no subprocesses to wait on. That is a direct consequence of the
no-external-processes rule, and it inverts the usual language-server sizing
instinct.

## Interfaces

| Surface   | Transport             | For                                                                  |
| --------- | --------------------- | -------------------------------------------------------------------- |
| LSP       | stdio                 | editors, and agent harnesses that speak raw LSP                      |
| MCP       | the daemon socket     | agents — batch/composite questions, backed by the relationship graph |
| batch CLI | one process, JSON out | CI, and the simplest possible integrations                           |

MCP is a co-equal front-end, not a wrapper bolted on afterwards. An agent asking
"what breaks if I change this" should get one answer from one call, not compose
forty LSP requests to derive it.

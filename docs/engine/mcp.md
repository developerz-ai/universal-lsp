# MCP front-end

The agent surface ([ADR 0012](../architecture/decisions/0012-agent-surface-mcp-tools.md)).
Code: `engine/src/mcp/`, over the shared JSON-RPC layer in `engine/src/rpc/` and
`engine/src/transport/`. Run it: `ulsp serve --mcp --no-daemon` (runner mode,
[ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md)).

## Protocol versions

`initialize` answers the client's `protocolVersion` when it is in this list, and the
newest entry otherwise — the client then decides whether to disconnect (MCP
lifecycle). The list is `rpc::mcp_protocol_versions` in
`engine/include/engine/rpc/session.hpp`; this table and that array change together.

| Version      | Why it is supported                                                                                                |
| ------------ | ------------------------------------------------------------------------------------------------------------------ |
| `2025-11-25` | Current revision. Tool names `[A-Za-z0-9_.-]{1,128}`; bad tool arguments are a tool error (`isError`), not -32602. |
| `2025-06-18` | What most hosts send today. No JSON-RPC batching.                                                                  |
| `2025-03-26` | Older SDKs. Its one MUST we would otherwise miss — accepting JSON-RPC batches — is implemented for MCP sessions.   |

Not supported: `2024-11-05` (no tool annotations; a client sending it is answered
with `2025-11-25`). Adding a revision means reading its changelog for MUSTs first.

## Transport

stdio, one JSON-RPC message per line (`\n`, a trailing `\r` tolerated, blank lines
skipped). A line over 64 MiB ends the session: the stream cannot be resynchronised.
stdout carries only protocol messages; logs go to stderr as JSON lines. The process
exits on stdin EOF after answering what is still in flight, on SIGTERM / SIGINT /
SIGHUP, and on parent death (Linux `PR_SET_PDEATHSIG`; macOS kqueue `NOTE_EXIT`).

## Lifecycle

`ping` is answered in every phase. Before `initialize`, any other request is
`InvalidRequest` (-32600) and notifications are dropped. A second `initialize` is
`InvalidRequest`. There is no shutdown request: closing stdin ends the session.

## Requests

| Method                    | Where it runs    | Answer                                                                                                                      |
| ------------------------- | ---------------- | --------------------------------------------------------------------------------------------------------------------------- |
| `initialize`              | I/O thread       | `protocolVersion`, `capabilities.tools.listChanged: false`, `serverInfo` (`ulsp`, engine version), `instructions` (≤ 1 KiB) |
| `ping`                    | I/O thread       | `{}`                                                                                                                        |
| `tools/list`              | interactive pool | every tool: `name`, `description`, `inputSchema`, `annotations` (`readOnlyHint`, `destructiveHint`, `openWorldHint: false`) |
| `tools/call`              | interactive pool | `content: [{type: "text", text}]`, `isError`                                                                                |
| `notifications/cancelled` | I/O thread       | stops the request's stop token; the cancelled request gets **no** response                                                  |

`_meta.progressToken` on a request turns `RequestContext::progress` into
`notifications/progress` (`progress` strictly increasing, optional `total`, `message`).

## Tool results

Text, never JSON (ADR 0012). A tool that throws a `core::Error` — an index that is
missing, an argument of the wrong type — answers `isError: true` with the error's
cause and fix, so the agent can correct itself. Only an unknown tool name is a
JSON-RPC error (`InvalidParams`, -32602).

## Tools

| Tool     | Status  | Returns                                          |
| -------- | ------- | ------------------------------------------------ |
| `status` | shipped | `status`, `summary`, `version`, `uptime_s` lines |

The rest of ADR 0012's set lands with plan 101 slice 13.

## Adding a tool

One file in `engine/src/mcp/tools/` exporting a `ToolSpec` factory, declared in
`engine/include/engine/mcp/tools.hpp`, registered where the runner builds the
`ToolRegistry` (`engine/src/runner/runner.cpp`). `ToolRegistry::add` rejects a bad
name, a duplicate, or a schema whose `type` is not `object` at startup. The tool set
is fixed for the server's life. A new tool name needs an amendment to ADR 0012.

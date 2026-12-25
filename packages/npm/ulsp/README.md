# ulsp

Code intelligence for agents and editors from one native binary. `ulsp` indexes a repository into a
graph of its symbols and the calls, imports and references between them, keeps it in step with the
disk, and answers over **MCP** (agents), **LSP** (editors) and a **command line** (CI): where is this
defined, what uses it, what breaks if I change it. It parses the code itself: no language server,
compiler or network connection is needed to answer. `ulsp` is the program; the repository it is made
in is [universal-lsp](https://github.com/developerz-ai/universal-lsp).

## For everyone who works on your repository

Put this into `.mcp.json` at its root and commit it, or let
`npx -y @developerz.ai/ulsp@latest install --project` write it:

```json
{
  "mcpServers": {
    "ulsp": {
      "type": "stdio",
      "command": "sh",
      "args": [
        "-c",
        "command -v ulsp >/dev/null && exec ulsp serve --mcp; exec $(command -v bunx >/dev/null && echo bunx || echo npx -y) @developerz.ai/ulsp@latest serve --mcp"
      ]
    }
  }
}
```

It starts the ulsp a person has installed, without a network, and fetches this package with bunx or
npx for one who has none. Where there is no `sh`, on Windows outside Git Bash and WSL,
[do this](https://github.com/developerz-ai/universal-lsp/blob/main/docs/engine/distribution.md#windows).

## With your own agent

Any MCP client, nothing installed first:

```json
{
  "mcpServers": {
    "ulsp": { "command": "npx", "args": ["-y", "@developerz.ai/ulsp@latest", "serve", "--mcp"] }
  }
}
```

Or let it write the client's configuration (`claude`, `codex`, `cursor`, `opencode`, `zed`,
`vscode`; `--dry-run` shows the diff, `uninstall` takes it out again):

```bash
npx -y @developerz.ai/ulsp@latest install --client claude
```

The tool to start with is `explore`: a question or symbol names in; definitions, callers, tests and
line-numbered source out. `impact` says what a change reaches, and which tests cover it.

## On the command line

```bash
npm i -g @developerz.ai/ulsp
cd your-project
ulsp init
ulsp explore "a name, or a question"
ulsp impact someFunction
```

Every question takes `--json`, for scripts.

## What is in the package

A small launcher (Node 18 or later) and, as an optional dependency, the signed release binary of
your platform: Linux x64 and arm64, macOS 15 or later on arm64 and x64, Windows x64. npm installs
the one that matches; `--omit=optional` leaves you without a binary, and the launcher says so. No
install script runs. Published from the release workflow with npm provenance. `@latest` has `npx` ask
for the newest; without it npx may go on with the copy it has. A global install is npm's to update:
`npm i -g @developerz.ai/ulsp@latest`.

[Documentation](https://github.com/developerz-ai/universal-lsp#readme) ·
[what is stable](https://github.com/developerz-ai/universal-lsp/blob/main/docs/engine/stability.md) ·
[security](https://github.com/developerz-ai/universal-lsp/blob/main/SECURITY.md) ·
[issues](https://github.com/developerz-ai/universal-lsp/issues). Apache-2.0.
Maintained by [developerz.ai](https://www.developerz.ai).

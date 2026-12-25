# Coming from CodeGraph

For a repository that uses [CodeGraph](https://github.com/colbymchenry/codegraph). Its side is
`codegraph --help` and its README at 1.6.7 (As of 2026-12-24); ulsp's is
[cli.md](cli.md), [mcp.md](mcp.md) and [config.md](config.md).

## Switch

Each repository first: these steps need the `codegraph` command.

```bash
codegraph uninstall --location local --keep-cli --yes   # the project's MCP entry, instructions, permissions, hooks
codegraph uninit --force                                # .codegraph/ and its git sync hooks
git grep -n -i codegraph                                # CLAUDE.md prose, CI, scripts: by hand
```

- **Pass `--location local`.** `--yes` alone means global: it unwires every agent and removes the
  CLI.
- `git status` may show `.codegraph/.gitignore` deleted: commit that.

Then once per machine:

```bash
codegraph uninstall                      # choose global: agent configs, then the CLI
ulsp install --client claude --hooks     # --dry-run shows the diff; restart the agent
```

- `--client` writes user-level configuration. For an entry committed with a project, which works for
  people without ulsp too: `ulsp install --project`
  ([what it writes](distribution.md#for-everyone-who-works-on-your-repository)).
- `--hooks` is refused while `settings.json` already has `hooks.PreToolUse`: add
  [`hooks.json`](../../packaging/agents/claude-code/hooks.json)'s entry by hand.
- No permissions are written, so the agent asks before each tool. Allow the read tools you want
  (`mcp__ulsp__explore`, `mcp__ulsp__impact`). `mcp__ulsp__*` also allows `rename` and
  `edit_symbol`, which write files when called with `apply: true`.

## What is different

| Topic                | ulsp                                                                                                                         |
| -------------------- | ---------------------------------------------------------------------------------------------------------------------------- |
| First use over MCP   | no `init`: the first call indexes, the files it names first                                                                  |
| First use of the CLI | `ulsp init` once; a question without an index is exit 3                                                                      |
| Unfinished answers   | `status: partial` with `retry_after`, never `ok` or `not_found` ([mcp.md](mcp.md#the-index-behind-the-tools))                |
| Guessed edges        | marked, and `relations`, `impact` and `path` follow them only with `allow_heuristic` (`--allow-heuristic`)                   |
| A zero               | says which uses of the name no edge explains ([mcp.md](mcp.md#what-a-zero-says))                                             |
| A name of several    | `symbol`, `relations`, `path` take the only one outside tests, else refuse and list the `#handle`s (CLI: exit 2)             |
| Telemetry            | none, and the server never connects. What asks for a new release: [SECURITY.md](../../SECURITY.md#the-network)               |
| In the repository    | `.ulsp/index.json`, ignoring itself. The index is in `~/.cache/ulsp`. A leftover `.codegraph/` is never indexed              |
| `vendor/`            | indexed when git tracks 1 to 200 files in it; CodeGraph skips it by default ([what is left out](config.md#what-is-left-out)) |
| Large files          | symbols up to 1 MiB, a file entry up to 4 MiB; CodeGraph's limit is 4 MB                                                     |

## MCP tools

CodeGraph lists `codegraph_explore` alone unless `CODEGRAPH_MCP_TOOLS` names more. ulsp lists
all of its tools. An argument it does not know is refused: `maxFiles` is now `max_files`.

| CodeGraph           | ulsp                                                                                                |
| ------------------- | --------------------------------------------------------------------------------------------------- |
| `codegraph_explore` | `explore` (`query`, `max_files`, `projectPath`)                                                     |
| `codegraph_search`  | `search`                                                                                            |
| `codegraph_node`    | `symbol`; with only `file`, that file's outline                                                     |
| `codegraph_callers` | `relations` with `direction: "callers"` (the default)                                               |
| `codegraph_callees` | `relations` with `direction: "callees"`                                                             |
| `codegraph_impact`  | `impact` (`handles`, `diff` or `files_ranges`)                                                      |
| `codegraph_files`   | `map` with `mode: "file_tree"`                                                                      |
| `codegraph_status`  | `status`                                                                                            |
| no counterpart      | `path`, `structural_search`, `trace_to_symbols`, `settle`, `changes_since`, `rename`, `edit_symbol` |

## Commands

| `codegraph`            | `ulsp`                                                        |
| ---------------------- | ------------------------------------------------------------- |
| `init`                 | `init`                                                        |
| `uninit`               | no verb: delete `.ulsp/`; `cache prune` drops unused indexes  |
| `index`                | `index --rebuild`                                             |
| `sync`                 | `sync`                                                        |
| `status [--strict]`    | `status [--strict]`                                           |
| `query <words>`        | `search <words>`                                              |
| `explore`, `context`   | `explore`                                                     |
| `node <symbol>`        | `symbol <symbol>`; to read a file, use the agent's own reader |
| `callers`, `callees`   | `relations <symbol>`: both at once                            |
| `implementations`      | `relations <symbol>`; MCP `direction: "implementations"`      |
| `impact` (depth 2)     | `impact` (depth 3)                                            |
| `affected` (depth 5)   | `affected` (to the end; `--depth` cuts it)                    |
| `cycles`               | `cycles`                                                      |
| `files`                | `map --mode file_tree`                                        |
| `serve --mcp`          | `serve --mcp`                                                 |
| `daemon`               | `daemon status`, `daemon stop`                                |
| `install`, `uninstall` | the same, with `--client <name>` or `--project`               |
| `upgrade`, `version`   | by itself, or `update`; `--version`                           |
| `unlock`               | no verb; `doctor` names what is wrong and the fix             |
| `telemetry`            | none                                                          |
| `-p, --path <dir>`     | `--root <dir>`                                                |

In scripts and CI:

- Run `ulsp init` before `ulsp affected`.
- `affected` prints a list that is safe to run: every test file where nothing bounds the change (a
  lockfile, a route, `main`), with the reason on stderr. Exit 1 is left for what that list may miss
  ([which](cli.md#test-selection-in-ci)).
- `--json` is one `{status, summary, data, next}` line: rewrite what parsed CodeGraph's
  ([cli-json.md](cli-json.md)).

## Configuration

`codegraph.json` is not read. Write [`ulsp.toml`](config.md#ulsptoml). **Two keys share a name
and mean something else.**

| `codegraph.json`                   | `ulsp.toml`                                                                                        |
| ---------------------------------- | -------------------------------------------------------------------------------------------------- |
| `"exclude": ["static/"]`           | `[index]` `exclude = ["static/"]`                                                                  |
| `"include": ["Tools/"]` (force in) | `[index]` `exclude = ["!Tools/"]`. **Not** `index.include`: that indexes nothing but what it lists |
| `"extensions": {".tpl": "php"}`    | `[languages]` `"*.tpl" = "php"`. **Not** `index.extensions`: that is an allow-list of suffixes     |
| `"deprioritize": ["legacy/"]`      | `[index]` `rank_lower = ["legacy/"]`                                                               |
| `"webRoot"`                        | none                                                                                               |

| CodeGraph environment         | ulsp                                         |
| ----------------------------- | -------------------------------------------- |
| `CODEGRAPH_TELEMETRY`         | nothing to turn off                          |
| `CODEGRAPH_NO_DAEMON=1`       | `serve --mcp --no-daemon`                    |
| `CODEGRAPH_WATCH_DEBOUNCE_MS` | `[watch]` `quiet`, `max_wait` in `ulsp.toml` |
| `CODEGRAPH_PARSE_WORKERS`     | `ULSP_MAX_THREADS`                           |
| `CODEGRAPH_MCP_TOOLS`         | none: every tool is listed                   |
| `CODEGRAPH_DIR`, `_NO_WATCH`  | none                                         |

## What ulsp does not do

| CodeGraph has                                                                           | In ulsp                                                                                                          |
| --------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------- |
| ArkTS, Razor/Blazor, Metal, CUDA, Liquid, Pascal/Delphi, CFML, COBOL, VB.NET            | no plugin                                                                                                        |
| Astro, Dart, Erlang, Luau, Nix, Objective-C, R, Scala, Solidity, Svelte, Terraform, Vue | `syntax` tier: references by name, as candidates. `relations` and `impact` need `allow_heuristic` to follow them |
| Routes for more than 20 frameworks and routers                                          | fewer; no file-based routes such as Next.js ([what is not read](../plugins/authoring.md#routes))                 |
| Swift/Objective-C, React Native, Expo and Tauri bridges; `--cross-tier`                 | none                                                                                                             |
| `affected --filter <glob>`                                                              | none: what counts as a test is not configurable                                                                  |
| 19 agent targets, per-project install                                                   | `claude`, `codex`, `cursor`, `opencode`, `zed`, `vscode`, user-level; for a project, `.mcp.json`                 |
| A TypeScript library API                                                                | none: CLI `--json`, MCP, LSP                                                                                     |

Tier of each language: [languages.md](../plugins/languages.md).

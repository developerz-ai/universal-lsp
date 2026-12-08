# dz pack

What developerz.ai (dz) points at when it switches from codegraph to ulsp (plan 101
slice 26; the dz-side PRs live in that repo). Everything here is pinned on this side by
`tests/engine/dz_contract/` and `tests/engine/mcp/dz_format_test.cpp`.

| dz needs                         | ulsp                                                                                      |
| -------------------------------- | ----------------------------------------------------------------------------------------- |
| MCP server command (stdio)       | `ulsp serve --mcp --no-daemon`, cwd = the project (no `projectPath` needed)               |
| The one tool production calls    | MCP tool `explore` `{query}` — the codegraph_explore layout, parsed by dz's regexes as is |
| Build / repair the index         | `ulsp init <root>` (exit codes are verdicts: 0 ok, 1 false, 2 usage, 3 unusable, 4 error) |
| Cheap refresh                    | `ulsp sync <root>` prints `changed N files`                                               |
| "Is the index usable?"           | `ulsp status <root> --strict`, or stat `<root>/.ulsp/index.json`                          |
| Review at a sha                  | `ulsp index snapshot <dir>` + `ulsp init --base <dir>` on the review checkout             |
| Review blast radius (after flip) | MCP tool `impact` with `diff` (risk class, covering tests), `ulsp affected --diff -`      |
| After a coding-lane edit         | MCP tool `settle`                                                                         |

## Prompt line for dz agents

Use as is in a dz agent prompt that has the `ulsp` server mounted:

```text
One `explore` call (question or symbol names) returns definitions, callers, tests and
line-numbered source for this repo; `impact` with the diff lists what a change breaks
and which tests cover it. Grep is for strings, comments and non-code files.
```

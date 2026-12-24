## Code navigation: ulsp

The `ulsp` MCP server has a code index of this workspace: it builds it on first use and keeps
it in step with the disk, including edits no editor reported.

- **Start with `explore`** (`mcp__ulsp__explore`, or `ulsp explore <query>` in a shell
  or subagent). One call takes a question or symbol names and returns the definitions,
  who calls them, their tests and line-numbered source — usually all a Grep + Read loop
  would have found, in one round trip.
- **Before changing a symbol, run `impact`** (`mcp__ulsp__impact` with `handles` or a
  `diff`; `ulsp impact <symbol>` / `ulsp impact --diff -`): what depends on it, a risk
  class, and the tests that cover it. `ulsp affected --diff -` prints just the test files
  to run, all of them where nothing bounds the change.
- **Use the graph to look ahead.** A bug in one caller is often in its siblings: check
  every caller `impact` lists, fix the cause where they meet, and run the tests it names.
  Before you finish, `impact` on your diff shows what you changed without meaning to.
- Symbol lines carry a `#handle`; any tool accepts it in place of a name, which avoids
  same-name mixups.
- Orientation in an unfamiliar area: `mcp__ulsp__map` (a ranked repo map that fits a
  budget). Code-shaped search: `mcp__ulsp__structural_search` /
  `ulsp sg '<pattern>' --lang <id>` with `$X` (one node) and `$$$` (any run).
- Symbol edits: `mcp__ulsp__edit_symbol` and `mcp__ulsp__rename` preview by default
  (`apply: true` writes) and refuse an edit that adds parse errors.
- After writing files, `mcp__ulsp__settle` waits until the index has them.
- Grep stays the right tool for strings, comments, log messages, config values and
  files that are not code. A Grep for an identifier gets a note naming its indexed
  definitions (the ulsp hook); that note is a pointer to `explore`, not a result.

## Code navigation: ulsp

The `ulsp` MCP server has a code index of this workspace: it builds it on first use and
keeps it in step with the disk, including files written without an editor.

- **Start with the `explore` tool** (or `ulsp explore <query>` in a shell). One call
  takes a question or symbol names and returns the definitions, their callers, their
  tests and line-numbered source — what a `rg` + `sed -n` loop would assemble, in one
  round trip.
- **Before changing a symbol, call `impact`** with its handle or the working diff
  (`ulsp impact <symbol>`, `git diff | ulsp impact --diff -`): what depends on it, a
  risk class, and the covering tests. `git diff | ulsp affected --diff -` prints only
  the test files to run, all of them where nothing bounds the change.
- **Use the graph to look ahead.** A bug in one caller is often in its siblings: check
  every caller `impact` lists, fix the cause where they meet, and run the tests it names.
  Before you finish, `impact` on your diff shows what you changed without meaning to.
- Symbol lines carry a `#handle` that every tool accepts instead of a name.
- `map` gives a ranked repo map for orientation; `structural_search`
  (`ulsp sg '<pattern>' --lang <id>`) matches code shapes with `$X` and `$$$`.
- `edit_symbol` and `rename` preview unless `apply` is true, and refuse edits that add
  parse errors. `settle` waits until files just written are indexed.
- `rg` stays the right tool for strings, comments, config values and non-code files.

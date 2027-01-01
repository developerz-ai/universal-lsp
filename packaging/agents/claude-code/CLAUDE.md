## Code navigation: ulsp

The `ulsp` MCP server has parsed this repository: it knows which definition a call means, and
keeps in step with the disk, including edits no editor reported. A text search finds a name.
When several classes have a method of that name, or the answer is several calls away, ask ulsp.

- **Who calls X? Is X used? How does Y work?** `mcp__ulsp__explore` with `Class.method`,
  other names or the question (`ulsp explore <query>` in a shell or subagent). It lists the
  uses as `path:line` and says whether that is all of them, with the tests and the source.
- **What breaks if X changes? Which tests run it?** `mcp__ulsp__impact` with `handles` or a
  `diff` (`ulsp impact <symbol>`, `ulsp impact --diff -`), before the change and on your
  diff. A bug in one caller is often in its siblings: fix the cause where they meet.
  With `list: "tests"` it names just the test files to run (`ulsp affected --diff -`), all of
  them where nothing bounds the change.
- **How does A get to B?** `mcp__ulsp__path`. **What is in this repository?**
  `mcp__ulsp__map`. **Where is code of this shape?** `mcp__ulsp__structural_search` or
  `ulsp sg '<pattern>' --lang <id>`, with `$X` (one node) and `$$$` (any run).
- Symbol lines carry a `#handle`; any tool accepts it in place of a name.
- `mcp__ulsp__edit_symbol` and `mcp__ulsp__rename` preview by default (`apply: true`
  writes) and refuse an edit that adds parse errors. `rename` also moves a file or directory,
  its path given for the handle and the new path for the name, with every import that is proven
  to lead to it: not `git mv` and a search. What it could not follow the answer lists: an import
  that nothing places, a path in a string. Look at each.
  After writing files, `mcp__ulsp__settle` waits until the index has them.
- Grep stays the right tool for strings, comments, log messages, config values and files
  that are not code.

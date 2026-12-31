## Code navigation: ulsp

The `ulsp` MCP server has parsed this repository: it knows which definition a call means, and
keeps in step with the disk, including files written without an editor. A text search finds a
name. When several classes have a method of that name, or the answer is several calls away,
ask ulsp.

- **Who calls X? Is X used? How does Y work?** `explore` with `Class.method`, other names or
  the question (`ulsp explore <query>` in a shell). It lists the uses as `path:line` and says
  whether that is all of them, with the tests and the source.
- **What breaks if X changes? Which tests run it?** `impact` with its handle or the working
  diff (`ulsp impact <symbol>`, `git diff | ulsp impact --diff -`), before the change and on
  your diff. A bug in one caller is often in its siblings: fix the cause where they meet.
  With `list: "tests"` it names only the test files to run (`git diff | ulsp affected --diff -`),
  all of them where nothing bounds the change.
- **How does A get to B?** `path`. **What is in this repository?** `map`. **Where is code of
  this shape?** `structural_search` (`ulsp sg '<pattern>' --lang <id>`), with `$X` and `$$$`.
- Symbol lines carry a `#handle` that every tool accepts instead of a name.
- `edit_symbol` and `rename` preview unless `apply` is true, and refuse edits that add parse
  errors. `rename` also moves a file or directory, its path given for the handle and the new
  path for the name, with every import that is proven to lead to it: not `git mv` and a search.
  What it could not follow the answer lists: an import that nothing places, a path in a string.
  Look at each. `settle` waits until files just written are indexed.
- `rg` stays the right tool for strings, comments, config values and files that are not code.

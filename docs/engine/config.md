# Project config — `ulsp.toml`

Optional. A workspace with no config file indexes everything git does not
ignore, minus the [built-in excludes](#built-in-excludes).

| File                       | For                                            |
| -------------------------- | ---------------------------------------------- |
| `<root>/ulsp.toml`         | committed, shared by everyone on the project   |
| `<root>/.ulsp/config.toml` | local only (`.ulsp/` ignores itself, ADR 0014) |

Both present is an error: say which one wins by deleting the other.

**Invalid config fails loudly.** An unknown table or key, a wrong type, an
out-of-range number or a malformed pattern throws `ConfigError` naming the
file, the line, the key and the fix, and the workspace does not open. A typo
never silently means "index everything". Parser: `engine/src/workspace/toml_lite.cpp`;
schema checks: `engine/src/workspace/config.cpp`.

## Schema

```toml
[index]
# gitignore syntax, anchored at the workspace root. Stack on top of the
# built-in excludes AND override git: last match wins, "!" re-includes.
exclude = ["**/fixtures/", "!build/"]

# When set, only files covered by a pattern (the file itself or a parent
# directory) are indexed. Directories are still walked to find them.
include = ["src/", "tools/*.py"]

# When set, only files with one of these suffixes are indexed. Include the dot.
extensions = [".c", ".h", ".py"]

# Indexed, but their changes always take the background lane — even while open.
deprioritize = ["src/generated/"]

[languages]
# Pattern = plugin id. Overrides detection by name and content; last match wins.
"*.h" = "cpp"
"src/legacy/*.h" = "c"

[watch]
quiet_ms = 2500      # a burst ends after this much silence (1..60000)
max_wait_ms = 10000  # never wait longer than this from a batch's first event (>= quiet_ms)
```

| Key                  | Type             | Default | Notes                                           |
| -------------------- | ---------------- | ------- | ----------------------------------------------- |
| `index.exclude`      | array of strings | `[]`    | `!` allowed; empty strings and comments are not |
| `index.include`      | array of strings | `[]`    | positive patterns only                          |
| `index.extensions`   | array of strings | `[]`    | each starts with `.`, no `/`                    |
| `index.deprioritize` | array of strings | `[]`    | positive patterns only                          |
| `languages.<glob>`   | string           | —       | lowercase id: `[a-z0-9_+-]+`                    |
| `watch.quiet_ms`     | integer          | `2500`  | 1..60000                                        |
| `watch.max_wait_ms`  | integer          | `10000` | 1..60000, ≥ `quiet_ms`                          |

The debounce defaults follow [filesystem-changes.md](filesystem-changes.md):
2.5 s of silence lets a multi-file write or formatter run finish as one batch,
and the 10 s cap bounds latency under a burst that never goes quiet. Interactive
requests settle the pending batch immediately via `flush()`, so a query after a
write does not wait out the timer (ADR 0020). Lower both values only for a
workspace where background reindex latency matters more than batching writes.

## Layers

Optional architecture rules, checked by `ulsp check-layers` (exit 1 on a violation),
shown by `map` `architecture` and published as LSP warnings (code `layer`) on the
offending line.

```toml
[layers.ui]
paths = ["src/ui/", "src/app.ts"]   # gitignore patterns, WORKSPACE-relative
may_use = ["domain"]                # layers its files may depend on

[layers.domain]
paths = ["src/domain/"]
may_use = ["infra"]

[layers.infra]
paths = ["src/infra/"]
```

| Key                     | Type             | Notes                                                       |
| ----------------------- | ---------------- | ----------------------------------------------------------- |
| `layers.<name>.paths`   | array of strings | required, non-empty, positive patterns                      |
| `layers.<name>.may_use` | array of strings | names of declared layers; default `[]` (depends on nothing) |

A file belongs to the first declared layer whose paths cover it (file order). A
dependency (call, import, reference, extends ... — not `contains`) from a file in one
layer to a file in another that `may_use` does not list is a violation; files in no
layer are unconstrained, and a layer always may use itself. Only certain edges count:
a guessed edge never fails the gate. `[layers]` itself takes no keys.

## TOML subset

Tables (`[a]`, `[a.b]`), bare or quoted keys, `"basic"` and `'literal'`
strings, arrays of strings (multi-line, trailing comma), `true`/`false`,
decimal integers (`1_000` allowed). Floats, dates, inline tables, arrays of
tables, dotted keys and multi-line strings are rejected with the line number —
the schema needs none of them.

## How a path is decided

For each entry, the first source with an opinion decides:

1. **Config** — built-in excludes, then `index.exclude`, as one gitignore list.
2. **git** — `.gitignore` files (deeper beats shallower, including those in
   directories above the workspace root inside the same repository), then
   `$GIT_COMMON_DIR/info/exclude`, then `core.excludesFile` (read from
   `$XDG_CONFIG_HOME/git/config`, `~/.gitconfig` and the repo config; default
   `$XDG_CONFIG_HOME/git/ignore`). Parsed natively — no `git` process
   (ADR 0003). Matching is checked against real `git check-ignore` by
   `engine_gitignore_golden_test`.
3. A file must then pass `index.include` and `index.extensions`.

An ignored directory is never entered, so nothing under it can be re-included —
git's rule too. Symlinks are never followed or indexed (git records the link).

Not supported: `core.ignoreCase` (matching is case-sensitive) and `[include]`
directives in git config files.

## Built-in excludes

`.git`, `.ulsp/`, `.ulsp-tmp-*/`, `.codegraph/`, `node_modules/`, `vendor/`,
`third_party/`, `external/`, `extern/`, `deps/`, `.yarn/`, `bower_components/`, `Pods/`,
`Carthage/`, `generated/`, `__generated__/`, `dist/`, `build/`, `target/`,
`.venv/`, `.next/`, `__pycache__/`, `.hg/`, `.svn/`, `.jj/` — at any depth
(`engine/src/workspace/defaults.cpp`). Excluded directories are also not
watched, which is what keeps large trees under the inotify watch limit.

Then the workspace root's `.gitattributes`, read as text (git is never run):
a pattern carrying `linguist-vendored` or `linguist-generated` is excluded,
one that unsets them (`-linguist-vendored`, `linguist-generated=false`) is
re-included. `index.exclude` stacks on top of both, so vendored code can be
indexed on purpose — `exclude = ["!third_party/"]`, or `"!libs/**"` for a
`libs/** linguist-vendored` line. Re-included vendored trees still rank below
the user's own code in search and explore (`analysis::index::path_flags`).

Size tiers: ≤ 1 MiB parsed; ≤ 4 MiB indexed as a file node only; larger, not
indexed or hashed at all. Minified or generated files (`@generated` in the first
1 KiB, or a mean line over 300 bytes) are file-node-only regardless of size.

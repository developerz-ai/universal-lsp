# Configuration

Every setting there is: `ulsp.toml` for a project, [environment variables](#environment) for a
machine. Names, types and defaults are stable (`stability.md`), and
`engine_contract_settings_test` holds this page against the code.

**A time takes its unit**: `500ms`, `30s`, `10m`, `12h`, `7d`, `2w`. A bare number is refused,
and the message says what to write. A size takes `K`, `M` or `G` (`512M`), or is bytes.

## `ulsp.toml`

Optional. A workspace with no config file indexes what git tracks and what it does not
ignore, minus [what is left out](#what-is-left-out).

| File                       | For                                            |
| -------------------------- | ---------------------------------------------- |
| `<root>/ulsp.toml`         | committed, shared by everyone on the project   |
| `<root>/.ulsp/config.toml` | local only (`.ulsp/` ignores itself, ADR 0014) |

Both present is an error: say which one wins by deleting the other. So is one that is a
symbolic link, or is reached through one: put the file itself there. `ulsp.lock` follows the
same rule.

**Invalid config fails loudly.** An unknown table or key, a wrong type, an
out-of-range number or a malformed pattern throws `ConfigError` naming the
file, the line, the key and the fix, and the workspace does not open. A typo
never silently means "index everything". Parser: `engine/src/workspace/toml_lite.cpp`;
schema checks: `engine/src/workspace/config.cpp`.

### Edited while it is open

The next answer has it: a request, or without one the next batch of changes, reads the
settings again before anything else (`workspace::FollowedConfig`), and what they decide
differently is indexed, dropped or parsed in its other language. There is no command to run
and nothing to restart. The same holds for `.gitattributes`.

- **A mistake made then takes no answer away.** The settings from before stay in force,
  `settle` fails naming the line and the fix, and `status` shows it as `problem:`. To open a
  workspace, or to load one that was unloaded, the file has to be right.
- **A document an editor has open** keeps the language it was opened with until it is saved
  or opened again.
- **`.ulsp/config.toml`** is in a directory nobody watches: without a request it waits for a
  change elsewhere.

### Example

```toml
[index]
# gitignore syntax, anchored at the workspace root. Before every other rule,
# git's included: last match wins, "!" re-includes.
exclude = ["**/fixtures/", "!build/"]

# When set, only files covered by a pattern (the file itself or a parent
# directory) are indexed. Directories are still walked to find them.
include = ["src/", "tools/*.py"]

# When set, only files with one of these suffixes are indexed. Include the dot.
extensions = [".c", ".h", ".py"]

[languages]
# Pattern = plugin id. Overrides detection by name and content; last match wins.
"*.h" = "cpp"
"src/legacy/*.h" = "c"

[affected]
# Tests that can start the program although no code edge reaches them.
# gitignore syntax, anchored at the workspace root; positive patterns only.
outside = ["tests/e2e/*.py", "spec/**/feature_*.rb"]

[watch]
quiet = "2500ms"     # a burst ends after this much silence
max_wait = "10s"     # never wait longer than this from a batch's first event
```

### Keys

| Key                     | Type             | Default  | Notes                                                      |
| ----------------------- | ---------------- | -------- | ---------------------------------------------------------- |
| `affected.outside`      | array of strings | absent   | positive patterns, [Outside starters](#outside-starters)   |
| `index.exclude`         | array of strings | `[]`     | `!` allowed; empty strings and comments are not            |
| `index.include`         | array of strings | `[]`     | positive patterns only                                     |
| `index.extensions`      | array of strings | `[]`     | each starts with `.`, no `/`                               |
| `languages.<glob>`      | string           | none     | lowercase id: `[a-z0-9_+-]+`                               |
| `watch.quiet`           | duration         | `2500ms` | `1ms` to `1m`; at most `max_wait` when only that is set    |
| `watch.max_wait`        | duration         | `10s`    | `1ms` to `1m`, no less than `quiet`                        |
| `layers.<name>.paths`   | array of strings | none     | required, non-empty, positive patterns ([Layers](#layers)) |
| `layers.<name>.may_use` | array of strings | `[]`     | names of declared layers; empty: it depends on nothing     |

The debounce defaults follow [filesystem-changes.md](filesystem-changes.md):
they decide when a change nobody asked about is indexed in the background. A request
does not wait for them: it takes in every change made before it
([below the debounce](filesystem-changes.md#a-request-does-not-wait-for-the-debounce)).

### Layers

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

A file belongs to the first declared layer whose paths cover it (file order). A
dependency (call, import, reference, extends ... — not `contains`) from a file in one
layer to a file in another that `may_use` does not list is a violation; files in no
layer are unconstrained, and a layer always may use itself. Only certain edges count:
a guessed edge never fails the gate. `[layers]` itself takes no keys.

### Outside starters

Optional, checked by `ulsp affected`: tests that can start the program themselves even
though no indexed edge reaches them, because a request, a process or a framework names
them. `outside` takes gitignore-style positive patterns anchored at the workspace root,
as in `[layers.<name>] paths`; `!`, comments and empty strings are refused.

```toml
[affected]
outside = ["tests/e2e/*.py", "spec/**/feature_*.rb"]
```

When a change reaches such a place (a route, `main`, a framework-named class), only the
indexed test files matching these patterns are added to `ulsp affected`. `all` stays false
for that doubt, and the entry point stays in `--json` `doubts`, so the reason for the added
tests is visible. Tests found from code edges are still listed: the list only grows.

- **Key absent**: today's behaviour, every test file is listed for such a doubt, and when an
  entry point is the first reason the stderr line names `[affected] outside` as the way to bound
  it.
- **`outside = []`**: declares that no test starts the program from outside; adds none.
- **A pattern matching no indexed test file**: `ulsp affected` fails with exit 2
  (unusable), naming the pattern as written. Fix the pattern or point it at a test
  directory that exists. A malformed pattern (a `!`, a comment, an empty string) or a wrong
  type fails while the config is read, as [above](#ulsptoml) describes.

`[affected]` itself takes no keys. The patterns are checked when `affected` runs, against
the tests in the current index, not when the file is parsed; a config edit while a
workspace is open is picked up as [above](#edited-while-it-is-open).

### TOML subset

Tables (`[a]`, `[a.b]`), bare or quoted keys, `"basic"` and `'literal'`
strings, arrays of strings (multi-line, trailing comma), `true`/`false`,
decimal integers (`1_000` allowed). Floats, dates, inline tables, arrays of
tables, dotted keys and multi-line strings are rejected with the line number —
the schema needs none of them.

### How a path is decided

For each entry of a directory that is entered, the first with an opinion decides
(`workspace::Config::verdict`; why: [ADR 0031](../architecture/decisions/0031-what-git-tracks-outranks-a-name.md)):

1. **`index.exclude`**, one gitignore list.
2. **Never source**, whatever git tracks: `.git`, `.hg/`, `.svn/`, `.jj/`, `.ulsp/`,
   `.ulsp-tmp-*/`, `.codegraph/`, and what an editor leaves beside a file (`*.swp`, `*.swo`,
   `*~`, `.#*`, `4913`).
3. **`.gitattributes`** at the workspace root: a pattern with `linguist-vendored` or
   `linguist-generated` is left out, one that unsets them (`-linguist-vendored`,
   `linguist-generated=false`) is indexed.
4. **The directory's name**, against what git tracks ([below](#what-is-left-out)).
5. **git's ignore rules** — `.gitignore` files (deeper beats shallower, including those in
   directories above the workspace root inside the same repository), then
   `$GIT_COMMON_DIR/info/exclude`, then `core.excludesFile` (read from
   `$XDG_CONFIG_HOME/git/config`, `~/.gitconfig` and the repo config; default
   `$XDG_CONFIG_HOME/git/ignore`). They hide no file git tracks: of an ignored directory
   that holds some, exactly those are indexed. Matching is checked against real
   `git check-ignore` by `engine_gitignore_golden_test`.

A file must then pass `index.include` and `index.extensions`.

A directory that is not entered hides everything under it, so nothing there can be
re-included — git's rule too. Symlinks are never followed or indexed (git records the link).

Not supported: `core.ignoreCase` (matching is case-sensitive) and `[include]`
directives in git config files.

### What is left out

A directory's name is a guess, what git tracks is a fact.

| Name, at any depth                                                                                       | Left out                                                                                                          |
| -------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------- |
| `node_modules/`, `bower_components/`, `Pods/`, `Carthage/`, `.yarn/`, `.venv/`, `.next/`, `__pycache__/` | always: a tool's own directory, whoever committed it                                                              |
| `deps/`, `generated/`, `__generated__/`, `dist/`, `build/`, `target/`                                    | while git tracks no file in it; `deps/` also beside `mix.exs`, where Mix puts what it fetches                     |
| `vendor/`, `third_party/`, `external/`, `extern/`                                                        | while git tracks no file in it, or more than 200: a copy that large costs watches and drowns your code in ranking |

A submodule inside one of the last two rows' directories is left out too: it is another
repository.

Without a repository the names alone decide. What is left out is not watched either, which
is what keeps large trees under the inotify watch limit.

**It is never left out silently.** `ulsp init`, `ulsp status`, `ulsp doctor` and MCP `status`
name each directory and `.gitattributes` pattern, with the files git tracks there and the
line that brings it back; `--json` has it in [`index`](cli-json.md#index), and the `index:`
line of an MCP answer counts the source files left out while there are any:

```
left out of the index (a line under [index] in ulsp.toml brings one back):
  vendor/ (1839 tracked files, 1204 source): exclude = ["!/vendor/"]
  *.pb.go (.gitattributes; 4 tracked files, 4 source): exclude = ["!*.pb.go"]
```

"Source" is a file in a language whose calls ulsp records: only that can hold a caller an
answer misses. `exclude = ["/vendor/"]`, without the `!`, says you know: it stays out and is
no longer mentioned. What git ignores and does not track is not listed.

The line decides for that directory (step 1 above), whatever its name and size, and a
`.gitattributes` line about files in it no longer counts. What is inside is still judged by
git's ignore rules and the names above: a `node_modules/` in it stays out. Re-included vendored
trees rank below the user's own code in search and explore (`analysis::index::path_flags`).

#### `.git/index`

Read natively (`engine/src/workspace/git_index.cpp`): formats 2, 3 and 4, SHA-1 and SHA-256
repositories, split and sparse indexes, and a linked worktree's own. Files a sparse checkout
left off the disk do not count. Anything else, or a damaged file, is refused and reported:
the list read before stands, and without one the names decide. Compared with real
`git ls-files` by `engine_git_index_test`, which also changes every byte of every fixture;
the fuzz target is `fuzz_git_index`.

Not read: the index of a repository nested in the workspace that is not a submodule, and a
submodule's own. Names decide there.

Size tiers: ≤ 1 MiB parsed; ≤ 4 MiB indexed as a file node only; larger, not
indexed or hashed at all. Minified files (a mean line over 300 bytes) are file-node-only
regardless of size. So is a file whose parse takes over 10 s of processor time, listed
under `failures` in `ulsp status --json`: no file somebody wrote does, and one nested tens
of thousands deep would hold a worker for minutes. Loading a language's plugin and compiling its
queries, which its first file sets off, is not counted. Looking up a file's references may take 10 s
more: those left then have no edge, and the log names the file. A file whose name holds a control
character is not indexed, and `ulsp.toml`, `ulsp.lock` and ignore files over 4 MiB are
refused.

## Environment

Read when a process starts: a running daemon keeps what it started with (`ulsp daemon stop`).

| Variable                | Type     | Default                              | Meaning                                                                     |
| ----------------------- | -------- | ------------------------------------ | --------------------------------------------------------------------------- |
| `ULSP_CACHE_TTL`        | duration | 7d                                   | delete a workspace cache unused for this long; 0: never by age              |
| `ULSP_DAEMON_IDLE_EXIT` | duration | 30m                                  | a daemon with no session and nothing loaded exits after this long; 0: never |
| `ULSP_MAX_THREADS`      | count    | the cores, or the cgroup's CPU limit | at most this many worker threads                                            |
| `ULSP_MEMORY_BUDGET`    | size     | a quarter of the RAM, at most 4G     | loaded workspaces over this unload, the longest unused first                |
| `ULSP_NO_UPDATE_CHECK`  | switch   | unset                                | never look for a newer release: no automatic update, no notice              |
| `ULSP_WORKSPACE_GRACE`  | duration | 10m                                  | a workspace no session is attached to stays loaded this long                |
| `ULSP_WORKSPACE_IDLE`   | duration | 1h                                   | a workspace no request used for this long unloads, sessions attached or not |
| `APPDATA`               | path     | ~/AppData/Roaming                    | Windows: where clients keep their settings                                  |
| `CI`                    | switch   | unset                                | never look for a newer release: no automatic update, no notice              |
| `CODEX_HOME`            | path     | ~/.codex                             | where `ulsp install --client codex` writes                                  |
| `DO_NOT_TRACK`          | switch   | unset                                | never look for a newer release: no automatic update, no notice              |
| `HOME`                  | path     | -                                    | the base of the defaults below; Windows: USERPROFILE                        |
| `LOCALAPPDATA`          | path     | -                                    | Windows: the cache and the state directory                                  |
| `SSL_CERT_FILE`         | path     | the system's certificates            | certificate authorities for `ulsp update` and `ulsp plugin install`         |
| `USERPROFILE`           | path     | -                                    | Windows: the home directory                                                 |
| `XDG_CACHE_HOME`        | path     | ~/.cache                             | the caches: <this>/ulsp                                                     |
| `XDG_CONFIG_HOME`       | path     | ~/.config                            | git's global ignore file, the client configurations and the systemd units   |
| `XDG_RUNTIME_DIR`       | path     | the temporary directory              | the daemon's socket: <this>/ulsp                                            |
| `XDG_STATE_HOME`        | path     | ~/.local/state                       | what `ulsp install` wrote and the update settings: <this>/ulsp              |
| `LISTEN_FDS`            | count    | unset                                | systemd socket activation, with LISTEN_PID and NOTIFY_SOCKET                |

A `switch` is on when it has any value. A malformed value is exit 2, never a silent default.

`ULSP_DAEMON_IDLE_EXIT_MS`, `ULSP_WORKSPACE_GRACE_MS` and `ULSP_WORKSPACE_IDLE_MS` are the 0.x
names of three of these. `ulsp serve` and `ulsp daemon run` refuse them and name the new one with
its value: a setting that stopped working must not go unnoticed. `ulsp doctor` reads the
environment with the same check, so its `environment` row fails for what `serve` would refuse,
and warns of every other `ULSP_*` variable that nothing reads. It is the one command that a
malformed value does not stop.

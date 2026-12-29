# What 1.0 promises

What you can build on, what may change under you, and how to move between versions. The
reasons, and what was rejected: [ADR 0024](../architecture/decisions/0024-what-one-point-zero-promises.md).

ulsp follows semantic versioning from 1.0.0, over the surface below and nothing else.
graph-lite has its own version and is 0.x: its header and its file format may change in a
minor release ([its README](../graph-lite/README.md)).

## Stable

Unchanged until the next major version. Additions are not changes: a new tool, verb, flag,
JSON field, capability or optional argument can come in a minor release, so read what you know
and ignore the rest.

| Surface       | What                                                                                                                                                                    | Reference                                                                                                                                            |
| ------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------- |
| MCP           | tool and argument names, defaults, `explore`'s layout, the frame keys (`status`, `summary`, `index`, `root`, `problem`, `retry_after`, `next`, `cause`, `fix`, `retry`) | [mcp.md](mcp.md)                                                                                                                                     |
| CLI           | verbs, flags, exit codes, the fields of `--json`; the plain text of `--version`, `sync` and `affected`                                                                  | [cli.md](cli.md)                                                                                                                                     |
| LSP           | the capabilities advertised, the `ulsp/*` methods and their fields                                                                                                      | [lsp.md](lsp.md)                                                                                                                                     |
| Configuration | `ulsp.toml` keys, environment variables, their units and defaults                                                                                                       | [config.md](config.md), [environment](config.md#environment)                                                                                         |
| Index marker  | the path `.ulsp/index.json` and its fields                                                                                                                              | [ADR 0014](../architecture/decisions/0014-engine-cache-location-and-index-marker.md)                                                                 |
| Identity      | [symbol kinds](../plugins/kinds.md), how a qualified name is written, and that a `#handle` names one symbol for as long as its path, kind and qualified name last       | [ADR 0009](../architecture/decisions/0009-symbol-key-and-wire-identity.md), [0025](../architecture/decisions/0025-one-closed-vocabulary-of-kinds.md) |
| Plugins       | the manifest, `ulsp.lock`, and every schema key marked `stable`                                                                                                         | [Plugins](#plugins)                                                                                                                                  |
| Tiers         | the names `syntax`, `structure`, `semantics`, `relationships`                                                                                                           | [tiers.md](../architecture/tiers.md)                                                                                                                 |

A default counts, in a schema or in the words beside it: changing what an absent flag means is a
breaking change. So is what refuses a caller who was fine: a new limit or list of values on an old
argument, another order of operands, exit 1 from a command that never had it.
`tests/engine/contract/recorded.cpp` holds the MCP tools and the command line to this.

Two kinds of refusal can come in a minor release. The first is of an answer that is read as all there
is while the index is known to lack files: an editor's `references`, `implementation`, `rename`,
hierarchies and `ulsp/impact` then get `RequestFailed`, with the way out
([lsp.md](lsp.md#while-the-index-is-not-complete)). The second is of what would harm the machine or the
other clients of the shared daemon. There are three so far, each answered with what to do: a home or system directory
without a sign of a project is not indexed ([which](cli.md#which-repository)), a JSON-RPC batch of over
256 messages is not run ([mcp.md](mcp.md#transport)), and a client that does not read its answers is
not read on ([daemon.md](daemon.md#a-client-that-does-not-read)). What marks a directory as a project
(`.git`, `ulsp.toml`, `.ulsp/index.json`) stays.

The values of `status` in an MCP answer may grow. Take one you do not know as `partial`: there is
an answer to read, and it may not be the whole one.

## Not stable

May change in any release, a patch included:

- the wording of summaries, hints, warnings and errors (`status` and the exit code say what
  happened);
- the order of results, and which come first;
- plain CLI text, but for the three verbs above: use `--json`;
- the answers themselves. A better release finds more edges and drops wrong ones;
- the cache: its place, layout and format. Never read it, and delete it when you like;
- the handshake between `ulsp` and its daemon, but for the part by which an open session goes on at
  a daemon of another version ([daemon.md](daemon.md#a-session-outlives-its-daemon));
- what the schema marks `provisional`.

## Plugins

`engine = ">=M.N"` in `plugin.lua` means minor N **or later of major M**. ulsp 2.0 refuses a
plugin written for 1.x and says so; it never runs one on a guess.

| Part                                                                                                                                                                                                                                                                                                                                                                                                                                                               | Promise                        |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------ |
| identity, `languages`, `grammar`, `queries` (`tags`, `facts`, `locals`, `highlights`, `injections`), `extraction`, `imports`, `entrypoints`, `completion`                                                                                                                                                                                                                                                                                                          | stable                         |
| the capture vocabulary of those queries ([authoring.md](../plugins/authoring.md#tier-1-queries))                                                                                                                                                                                                                                                                                                                                                                   | stable, but for the next row   |
| `types`, `receivers`, `reopened`, `autoload`, `associations`, `runs`, `actions`, `tests`, `queries.folds`, `queries.outline`, `@definition.route` and `@route.*`, `@reference.association*`, `@literal.autoload_*`, `@literal.library`, `@literal.acronym`, `@literal.exported`, `@literal.assigned`, `@literal.declared`, `@binding`, `@scope.pattern`, `@reference.skip.unowned`, `reference.receiver`, `@receiver.interface` and `@definition.method.delegated` | provisional: any minor release |

[schema.md](../plugins/schema.md) marks each key. `ulsp plugin check <dir>` lists what a plugin
uses that is provisional: run it after each minor release.

## Deprecation

A name that is replaced keeps working until the next major version. Meanwhile it warns: on
stderr from the CLI, in the answer from MCP, once in the log of a daemon. The release notes and
the [migration table](#from-0x-to-10) of that major name the replacement.

## Support

- An install by script moves to the newest 1.x by itself, a day after its release
  ([automatic updates](distribution.md#automatic-updates)), and never to 2.0.
- The latest minor release gets fixes, security fixes included. There are no backports:
  the fix for 1.2 is 1.3 or a 1.2 patch, never a new 1.1.
- 0.x is not supported once 1.0.0 is out.
- graph-lite: the latest release.
- Report a bug with `ulsp report` ([crash-reports.md](crash-reports.md)), a vulnerability as
  [SECURITY.md](../../SECURITY.md) says.

## Platforms

Releases ship these five binaries and no other. A target that does not build stops the release.

| Target                       | Needs                                                                                                                                                                   | Built and tested on                             |
| ---------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------- |
| `linux-x64`                  | any distribution: the binary is static (musl), so there is **no glibc minimum**. CPU: x86-64-v2 (SSE4.2, about 2009 and later)                                          | built on Alpine 3.23, the whole suite on Ubuntu |
| `linux-arm64`                | any distribution, static as above. CPU: ARMv8-A                                                                                                                         | built on Alpine 3.23, run on Ubuntu             |
| `darwin-arm64`, `darwin-x64` | macOS 15.0 or later. CPU on x64: x86-64-v2                                                                                                                              | macOS 15, the whole suite on arm64              |
| `windows-x64`                | Windows 10 or Windows Server 2016, or later: what the C++ runtime inside it needs. Paths outside the system's code page: Windows 10 1903 or Server 2022. CPU: x86-64-v2 | Windows Server 2025, the whole suite            |

The suite runs on a debug build. The binary that ships is another one, optimised and on Linux
static, so each release tests that too, on the target's own system, before it is packaged: it has
to parse a sample of every language, answer `search`, `relations` and `impact` to the letter as
the suite expects, and serve MCP ([`binary-smoke.ts`](../../scripts/binary-smoke.ts)).

Not shipped: 32-bit CPUs, Windows on ARM (the x64 binary runs under its emulation, untested),
BSD. The npm launcher needs Node 18. The container is `linux/amd64` and `linux/arm64`.

The recipe behind the table: `docker/release.Dockerfile`, `cmake/ReleaseStatic.cmake` (the
CPUs), the `release-static` preset (`CMAKE_OSX_DEPLOYMENT_TARGET`) and
`scripts/release/native-build.ts`. No older Linux kernel or Windows than the one named is
tested. Raising a minimum is a minor release, named in its notes.

## From 0.x to 1.0

1. `ulsp update` (or your package manager's upgrade). From 0.2.1 or earlier: `ulsp self-update`.
2. `ulsp install --client <name>` for each client you use: it brings the entry an older version
   wrote up to date, `--dry-run` shows the diff. Restart the client.
3. `ulsp sync` in each repository, or nothing: a daemon indexes what it is asked about. Every
   version keeps a cache of its own, so the first `sync` builds the index anew. The old one goes
   a day after its last use. That first index costs more than it did, for the edges and
   definitions it finds: 1.2 to 1.5 times the work of 0.7.0, about twice for a large C++ project
   ([measured](performance.md#measured-a-cold-index-2026-12-24)).
4. Read the table below if you script the CLI, call MCP tools yourself, or write a plugin.

| Was in 0.x                                                                                                              | Is in 1.0                                                                                                                                               |
| ----------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------- |
| plugin `engine = ">=0.N"`                                                                                               | `engine = ">=1.0"`: a plugin runs within one major version. [Moving what `ulsp.lock` pins](../plugins/distribution.md#pins-for-another-version-of-ulsp) |
| plugin tables `scopes`, `test_markers`, `string_literals`, `imports.calls`, `imports.nodes`                             | gone, nothing read them. The captures of `locals` and `facts` do the work                                                                               |
| plugin `queries.textobjects`                                                                                            | gone, nothing read it                                                                                                                                   |
| plugin `grammar.path`, `.symbol`, `.abi`                                                                                | gone, always refused. `grammar = { official = "<id>" }`                                                                                                 |
| `status --json`: `languages.<id>.level` (`T1`, `T1+tags`, `T2`)                                                         | `languages.<id>.tier` (`syntax`, `structure`, `semantics`); MCP `status` prints `tier` too                                                              |
| LSP `ulsp/status`: `tier` was `structure` for each language with tags                                                   | the tier `ulsp status` reports                                                                                                                          |
| the cache at `<cache home>/ulsp/<hash>/`                                                                                | `<cache home>/ulsp/<hash>-<version>-f<format>/`; read `cache_dir` in the marker or `status --json`                                                      |
| `ULSP_DAEMON_IDLE_EXIT_MS`, `ULSP_WORKSPACE_GRACE_MS`, `ULSP_WORKSPACE_IDLE_MS`                                         | without `_MS`, and with a unit: `ULSP_DAEMON_IDLE_EXIT=30m`                                                                                             |
| `ulsp.toml`: `watch.quiet_ms`, `watch.max_wait_ms`                                                                      | `watch.quiet = "100ms"`, `watch.max_wait = "500ms"`                                                                                                     |
| `ulsp.toml`: `index.deprioritize`                                                                                       | gone, it had no effect: delete the line. `index.rank_lower` ranks files below the rest                                                                  |
| MCP `rename`: `include_candidates`                                                                                      | `allow_heuristic`                                                                                                                                       |
| MCP `rename`, `edit_symbol`: wrote what was proven and left the rest                                                    | refused while a use of the name is not proven; `keep` leaves one, `allow_heuristic` renames it                                                          |
| MCP and LSP rename: one part of a C# partial class, a reopened Ruby class or a merged TypeScript type                   | all parts in its scope; refused, the others listed, where another file may add to it. `edit_symbol` names those that stay                               |
| MCP `map` `unreferenced`: every definition without an edge                                                              | those no use was found of; how many others are not proven unused is said                                                                                |
| `impact --diff`: exit 0 for a file the index does not have                                                              | exit 1, the file on stderr and in `not_indexed`                                                                                                         |
| `affected`, `impact --diff`: input that is no diff read as "nothing changed"                                            | exit 2                                                                                                                                                  |
| MCP `symbol`: `name`; `dedup` on by default                                                                             | `handle`; `dedup` off by default                                                                                                                        |
| MCP: an unknown `kind` or `lang`, a `budget_chars` out of range, were ignored or clamped                                | refused, with the values allowed                                                                                                                        |
| `path --json`: one shape for `--k 1`, another above                                                                     | `paths[]` always                                                                                                                                        |
| `relations`: every edge                                                                                                 | 50 each way unless `--limit` says more; `total_incoming`, `total_outgoing` and `truncated` say when it cut                                              |
| `impact --json`: `truncated` for the limit and the depth                                                                | `truncated`: the limit cut the list; `deeper`: the depth did                                                                                            |
| MCP `impact`, `ulsp/impact`: files, tests and risk of the first `limit` dependents                                      | of them all; `limit` cuts the list, and `ulsp/impact` has `total` and `deeper`                                                                          |
| MCP `impact`: `limit` up to 5000; a list it cut offered a smaller `depth`                                               | `limit` up to 200; a list it cut offers the `cursor` of the rest in `next:`                                                                             |
| `symbol`, `relations`, `impact` with `--json`: a zero, and nothing on what it is worth                                  | `unexplained_uses[]`: `uses` no edge explains, `aliases` (imports that give it another name), `strings` that spell it                                   |
| `check-layers --json`: `from`, `to` were names                                                                          | symbol objects                                                                                                                                          |
| `doctor --json`: `ok`                                                                                                   | `status` and `fix`                                                                                                                                      |
| `update`, `install`, `plugin`: exit 1 when a file or the network failed                                                 | exit 4; `plugin check` still exits 1 for an invalid plugin                                                                                              |
| a wrong `ULSP_*` value, a wrong file given to a command, an output file that is there already: exit 3 or 4              | exit 2: 3 is for the repository alone                                                                                                                   |
| ignored: an empty path (`--root ""`), a `--base` that is no index, `sg --rules` with `--lang`, `--limit` or `--dry-run` | refused, exit 2                                                                                                                                         |
| `symbol`, `relations`, `path`: a name of several symbols answered for the first, or listed them all                     | exit 2, with the handle of each; `impact` starts from every one                                                                                         |
| a `#handle` was 6 digits, whatever other symbol shared them                                                             | as many as name one symbol; one that two symbols share is answered with both                                                                            |
| MCP `symbol`, `relations`, `path`: an ambiguous name answered for the best ranked match, or for every one               | `refused`: each symbol of the name with its handle. `impact` starts from every one and says so                                                          |
| `affected --limit`: stopped the walk after so many dependents, and said nothing                                         | cuts the list of test files alone; `total`, `truncated` and `deeper`, a line on stderr, and exit 1                                                      |
| `affected`: exit 0 with a list that may miss a test; `--depth` was 8                                                    | always a list that is safe to run: every test file where nothing bounds the change (`all`); exit 1 where even that may miss one; any depth              |
| `sg --rewrite --json`: `refused[]` was a path                                                                           | `{path, reason}`                                                                                                                                        |
| `next` of `--json`: also prose, and commands with a `<placeholder>`                                                     | commands that run as they are; advice is in `summary`                                                                                                   |
| an option that takes one value, given twice: the last won                                                               | refused, exit 2                                                                                                                                         |
| a command or `ulsp serve` started in a subdirectory: that was the repository, with an index of its own                  | the repository it is in: the nearest index above, else the top of the git repository; `--root .` for that part                                          |
| `sg <path>`, `map <focus>`: the start of a path from the root; 0 matches where nothing is                               | a file or a directory, from the current directory; exit 2 where nothing is indexed, in a rule of `sg --rules` too                                       |
| MCP `paths`, `path`, `focus`: the start of a path; 0 matches where nothing is                                           | a file or a directory, from the root or absolute; an error where nothing is indexed                                                                     |
| `affected --stdin`: paths from the current directory                                                                    | from the root, as `git diff --name-only` writes them and `--diff` reads them                                                                            |
| `plugin`: exit 2 for a wrong or missing `ulsp.lock`, or while another `plugin` command runs                             | exit 3, as everywhere                                                                                                                                   |
| MCP `search` with `federated`: `not_found` for what another repository alone has                                        | `ok`, and the summary names the repository                                                                                                              |
| a kind of its own in each language: an enum was a `type`, a Go or C struct a `class` or `type`, a constant a `field`    | [one list](../plugins/kinds.md), the same idea everywhere: `struct`, `interface`, `enum`, `enum_member`, `constant`                                     |
| kind `doc_section`                                                                                                      | `section`                                                                                                                                               |
| kinds `namespace`, `trait`, `property`, `type_alias`                                                                    | `module`; `interface`, or `class` for a PHP trait; `field`; `type`                                                                                      |
| PHP: `App::Models::User::find`                                                                                          | `App\Models\User::find`. What you ask for may still write `.` or `::`                                                                                   |
| a name in itself: C `Point.Point.x`, YAML `defaults.defaults`                                                           | once: `Point.x`, `defaults`                                                                                                                             |
| the `#handle` of a symbol whose kind or name changed so                                                                 | another: look the symbol up again                                                                                                                       |
| plugin `@definition.<kind>` of an unknown kind: failed at the first file of the language                                | refused by `ulsp plugin check` and `install`, with the list                                                                                             |

## Going back

`ulsp update --rollback` puts back the binary the last update replaced, and again to undo that;
`ulsp update --version X.Y.Z` installs exactly one. An automatic update undoes neither
([what you choose stands](distribution.md#automatic-updates)). With a package manager: its own downgrade
(`npm i -g @developerz.ai/ulsp@X.Y.Z`). The older version finds the index it left, if it was used
within the last day, else builds one. Then run its `ulsp install --client <name>` again.

`ulsp update` runs the new binary before it replaces the old one, and refuses one that does not
start on this machine. Should ulsp not start all the same, `--rollback` cannot either. The binary the
last update replaced is beside it; put it back by hand:

```bash
mv ~/.local/bin/.ulsp.previous ~/.local/bin/ulsp
```

On Windows, in PowerShell and in `%LOCALAPPDATA%\Programs\ulsp\bin`:
`Move-Item -Force .ulsp.previous.exe ulsp.exe`. Without one, the install script with
`--version vX.Y.Z` puts any release in its place.

A 0.x binary does not see, and so never removes, the caches of 1.0. To drop them:
`rm -rf ~/.cache/ulsp/*-f*`.

## Removing all of it

In this order: the first steps need the binary.

```bash
ulsp uninstall --client claude      # each client you installed: its configuration as it was
ulsp daemon stop
ulsp service uninstall              # only if you ran `ulsp service install`; it says what to disable first
```

Then the binary, the way it came: `rm ~/.local/bin/ulsp ~/.local/bin/.ulsp.previous` for the
install script and `ulsp update`, else `npm rm -g @developerz.ai/ulsp`, `scoop uninstall ulsp`,
`winget uninstall DeveloperzAI.ulsp`, `sudo apt remove ulsp`, `sudo dnf remove ulsp`. Then what
it wrote:

| Where                                                                       | What                                                                      |
| --------------------------------------------------------------------------- | ------------------------------------------------------------------------- |
| `$XDG_CACHE_HOME/ulsp`, else `~/.cache/ulsp`; Windows `%LOCALAPPDATA%\ulsp` | indexes, installed plugins, the daemon's log, crash files                 |
| `$XDG_STATE_HOME/ulsp`, else `~/.local/state/ulsp`; Windows as above        | what `ulsp uninstall` restores from (so uninstall first), update settings |
| `$XDG_RUNTIME_DIR/ulsp`, else `ulsp-<uid>` in the temporary directory       | the daemon's socket and locks; gone at logout                             |
| `<repository>/.ulsp/`                                                       | the index marker, and your `config.toml` if you wrote one                 |

`ulsp.toml` and `ulsp.lock` in a repository are yours. So are the copies of a client's
configuration that `install` and `uninstall` keep beside the file they replaced, and name when
they do. Nothing else is written, and nothing needs root.

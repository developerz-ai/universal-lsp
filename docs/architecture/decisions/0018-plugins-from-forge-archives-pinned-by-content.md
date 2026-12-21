# 0018 — Community plugins are fetched as forge archives by an explicit command, pinned by commit and content hash

**Status:** Accepted
**Date:** 2026-12-14

## Context

- Spec §8 and phase 10: plugins are git repositories, installable by URL, pinned
  for reproducibility in a checked-in lockfile.
- [0003](0003-no-external-language-servers.md): no subprocess. `git clone` is out,
  and the product must work where `git` is absent.
- [0016](0016-distribution-and-explicit-self-update.md): a serving process performs
  no network I/O; network code lives in `engine/src/update/` and is never linked
  into `ulsp_engine`. It already holds an HTTPS GET client (mbedTLS), a gzip
  inflater (tinf), sha256 and atomic publication.
- [0017](0017-git-history-as-piped-text.md) rejected a native pack reader and
  libgit2 for history. The reasons hold here too: a large parser of untrusted
  binary input, or a licence outside [0011](0011-vendored-dependency-set.md).
  Smart-HTTP also needs `POST`, a pack/delta decoder and a streaming inflater;
  the vendored client and tinf provide none of them.
- Every forge serves `git archive` output for a ref over plain HTTPS GET, and
  `git archive` records the commit id in the tarball's pax global header
  (`comment=<id>`; `git get-tar-commit-id` reads the same field).
- A plugin is Lua the daemon runs, sandboxed and budgeted (slice 17). What a
  project pinned must be what every machine loads.
- A forge's tarball bytes are not stable: GitHub changed its gzip output in
  2023 and broke every checksum taken over the archive file.
- A community grammar library is declared but not loadable
  (`open_community_grammar`); an installed plugin runs no native code.

## Decision

**Fetching is an explicit command; serving never fetches.**

```
ulsp plugin install <git-url>[@<ref>]   fetch, validate, pin in ulsp.lock
ulsp plugin install                     fetch what ulsp.lock pins and the store lacks
ulsp plugin update [<name>]             resolve the pinned refs again
ulsp plugin remove <name>
ulsp plugin list
ulsp plugin check <dir>                 validate a local plugin directory
```

Each takes `--root <dir>` (default: the current directory). Only `install` and
`update` reach the network, through `update::http_get`, from `ulsp_install`
— a library of the `ulsp` executable's command dispatch, never part of
`ulsp_engine`. This amends 0016's "none outside the update command" to "none
outside the update and plugin-install commands"; the `no-network` guard is
unchanged, because no socket, TLS or HTTP API is named outside
`engine/src/update/`.

**The transport is the forge's own tarball of one ref.**

| Host                     | URL                                          |
| ------------------------ | -------------------------------------------- |
| `gitlab.com`, `gitlab.*` | `<repo>/-/archive/<ref>/<name>-<ref>.tar.gz` |
| every other host         | `<repo>/archive/<ref>.tar.gz`                |

The second shape is GitHub's, Gitea's, Forgejo's and Codeberg's. `<ref>` is a
tag, a branch, a full commit id, or `HEAD` when none is given. The resolved
commit is read from the archive's pax global header. An archive without one is
accepted only when the ref already is a full commit id; a commit-id ref whose
archive names another commit is refused.

**The lockfile is `ulsp.lock`, version 2, at the workspace root** (TOML subset,
`engine/include/engine/plugin/lockfile.hpp`):

```toml
version = 2

[plugin.toy-lang]
git = "https://example.com/o/toy-lang"
ref = "v1.2.0"
commit = "0123456789abcdef0123456789abcdef01234567"
content = "sha256:<64 hex>"
```

- The table key is the plugin's own `name`. One name, one repository.
- `git` is https (plain http only to a loopback host, as the HTTP client itself
  allows), with no credentials, query or fragment: the value is checked in. A
  refused URL is never echoed: at most its scheme and host, and only when the
  text holds no `@` at all.
- `content` is the sha256 of the listing `<sha256 of file>  <path>\n` over the
  files **of the extracted archive** in bytewise path order — what the forge
  exports, after `export-ignore`, not what a checkout holds. It is over the
  extracted files, so it survives a forge re-compressing its archives.
- The two pins answer different questions. `commit` says which commit a ref
  named, so a moved ref is seen as a new commit. `content` says which files were
  exported, so a commit whose archive changes is seen as other bytes. A tag
  moved to a commit that exports identical files changes `commit` only.
- **Version 1** (`git` and `commit` only, documented before any tool wrote it)
  is still read. Its pins carry no content hash, so nothing loads them and no
  command but the migration rewrites the file: `ulsp plugin install` with no
  URL fetches each pin at its exact commit, records the hash of what the forge
  served, and writes version 2 with `ref` set to the commit id.

**The plugin store is `<cache base>/plugins/<content hex>/`** (cache base as in
[0014](0014-engine-cache-location-and-index-marker.md)), content-addressed and
shared by every project that pins the same bytes. A tree is staged in a private
directory of the store, validated, and renamed into place; the lockfile is
staged and renamed over. A refused plugin changes neither.

**Validation is the daemon's own load, run before anything is published:**
`check_plugin_dir` (schema, rules, grammar, every callback pinned), then one
`Registry` over the official plugins, the project's other pins and the new
plugin, which refuses a clash of names, language ids, file names or
extensions. The archive reader refuses links, special files, paths that leave
the tree, paths differing only by case, more than 2048 files or 64 MiB.

**Loading is offline and verified.** `plugin::load_locked_plugins(root, store,
options)` lives in `ulsp_engine` and reads only the lockfile and the store. For
each pin it hashes the stored tree against `content` and builds the plugin from
the very bytes it hashed; a tree that does not match is an `IntegrityError`, a
pin the store lacks is a `PluginError` naming `ulsp plugin install`. Both are
errors of that function's callers: the daemon and the batch CLI, since the
amendment below. The hash is a small SHA-256 in `engine/src/plugin/`: the serving library still
links no TLS library.

**Changes are all-or-nothing and serialized.** A mutating command takes the
project's lease (`<root>/.ulsp/plugin.lease`, beside the lockfile, so it holds
across cache directories), stages and validates every tree it needs, checks the
whole resulting set of pins together (every other pin must be in the store and
match its hash), hashes every store directory a new tree would land on, stages
the new lockfile, and only then publishes trees and renames the lockfile. A
failed rename in that last step leaves the old lockfile and, at worst,
unreferenced trees in the store. A repository is one pin: installing a commit
that is already pinned with other content, or under another manifest name, is
refused by repository URL.

**One-way doors named here:** the six `ulsp plugin` verbs and `--root`; the
`ulsp.lock` file name, its version 1 and version 2 keys and the `content`
definition. The
store layout is not a contract.

## Consequences

- No new dependency and no new parser of git's formats. The one new parser of
  untrusted input is a ustar/pax reader that keeps only regular files.
- A project is reproducible from `ulsp.lock` plus either network access once
  (`ulsp plugin install`) or a pre-filled store (CI caches `~/.cache/ulsp/plugins`).
  A caller of `load_locked_plugins` in a sandbox with zero egress loads the
  same bytes or fails naming the command.
- Trust is trust-on-first-use of the forge over TLS, then the content hash. There
  is no author signature: a compromised forge at first install is not detected.
- Only forges with one of the two URL shapes work. Bitbucket and bare
  `git-http-backend` hosts do not; neither do private repositories, because no
  credential is ever read or stored.
- A forge whose archives omit the pax commit id supports commit-id pins only.
- `export-ignore` and `export-subst` attributes shape the archive, so the
  pinned content is the archive's tree, not necessarily the commit's.
- Unreferenced store entries are never collected automatically; they are small.
  The store is a cache only while the forge still serves each pinned commit
  with the pinned files: for a pin whose repository is gone or rewritten, the
  stored tree is the last copy.
- File names Windows cannot keep apart (a trailing dot or space, device names,
  `< > : " | ? *`) are refused on every platform, so a pin means the same files
  everywhere.
- A plugin repository is exactly one plugin with `plugin.lua` at its root.

## Alternatives rejected

- **Spawn `git`.** Violates 0003, and fails where git is absent.
- **libgit2.** GPLv2 with a linking exception, outside 0011's allowlist; a large
  C surface for one fetch.
- **A native smart-HTTP client and pack reader.** `POST`, pkt-line negotiation,
  a streaming inflater that reports consumed input, delta resolution and object
  hashing: months of security-sensitive parsing to obtain the same tree a forge
  already serves as one GET.
- **The forge's REST API to resolve refs.** One code path per forge, rate limits,
  and API tokens; the pax header answers the same question on every forge.
- **Hashing the tarball.** Breaks whenever a forge changes compression settings.
- **Pinning the commit only.** A commit id does not authenticate a tarball: the
  client never sees git objects, so it cannot recompute the id. The content hash
  is the only thing it can check.
- **Fetching from `serve` when a pin is missing.** Network egress from a serving
  process (0013, 0016); a CI lane would depend on a forge being up.
- **Vendoring plugins into the repository (`.ulsp/plugins/`).** Reproducible, but
  every plugin update becomes a source diff in the user's project, and spec §8
  asks for a lockfile-like manifest. A user can still check a plugin directory in
  and `ulsp plugin check` it.
- **Trusting the store without re-hashing it.** Cheaper, and the store is the
  user's own 0700 directory — but then the lockfile pins what was fetched, not
  what runs. A stored plugin is hashed before every load.
- **Linking mbedTLS into the serving library for its SHA-256.** 0016 keeps TLS
  out of `ulsp_engine`; one hash function does not need a TLS library.
- **Opening version 1 in place for the new keys.** A hand-written version 1
  file would fail as "missing `ref`" while claiming a supported version.
- **A registry or short-name index.** Spec §8 defers it; a URL is enough.

## Amendment 2026-12-20 — the daemon serves installed plugins

Loading a pin was not serving it. Six things had to change together, because
any one alone gives an answer that is wrong without saying so (a plugin
language missing from a lookup is not an error: its imports resolve to
nothing). Issue #357.

**1. A language id of its own.** `parse::Language::id()` is the plugin's
language id, `grammar().id` its grammar's: a `starlark` plugin on the Python
grammar is registered, indexed and cached as `starlark`. The id is hashed into
the extractor version only when it differs from the grammar's — one extra
frame after the revision — so the split adds no frame for an official
language: its version is its grammar's id and the extractor revision, as
before the split (`analysis_plugin_languages_test` spells them out; a revision
bump still moves every key, as it always did). An
installed language's version also hashes its plugin.lua: its resolvers,
callbacks and claims shape no facts, yet a new version of them must detect and
resolve its files again. An
official plugin's id must still be its grammar's, and an official plugin may
not have Lua callbacks (the language table refuses both at build time).

**2. One registry per workspace, passed to every lookup.** The workspace's
`LanguageRegistry` is the official languages — the very `Language` objects,
shared with `builtin()` and its compiled queries — plus the installed ones
(`LanguageRegistry::extend`, `parse::with_plugins`). It reaches every place a
language is looked up: the resolver (`Resolver`/`CodeGraph` take it: imports,
extraction rules), each `IndexSnapshot` (`languages()`: `map`,
`structural_search`, the write tools, the CLI's stats), each open document
(`DocView::registry()`: semantic tokens, injections) and each `Language`
itself (`type_rules()` — a per-language `RuleIndex` — `completion()`,
`callbacks()`). `scripts/lint/workspace-languages.ts` refuses
`LanguageRegistry::builtin()` and the official-only type tables anywhere but
their definitions and the three places that pick the base registry.

**3. Detection per folder.** `lsp::Documents` asks, per document, for the
languages of the folder holding it (`Service::languages_of` →
`WorkspaceHost::languages()`); outside every folder, the official ones.

**4. A replaceable registry.** `session::WorkspaceLanguages` owns a
workspace's current registry as a `shared_ptr`. `refresh` stats `ulsp.lock`
(inode, size, mtime) at every request and background tick, compares bytes
only when that moved, and on a change the host checkpoints and reopens its
index with the new registry. Whoever took the old one — a snapshot, an index
being torn down, an open document — keeps it alive until it lets go. An open
document keeps the languages it was parsed with until it is parsed afresh (a
save, a relabel); a new document gets the new ones. A lockfile whose plugins
do not load unloads the workspace and fails its requests with the error,
naming `ulsp plugin install`: never an answer from languages the lockfile no
longer names. Documents of such a folder fall back to the official languages,
as they do for a bad `[languages]` override.

**5. A warm start notices a new language.** A checkpoint records the ids and
versions of the languages it was taken with. When they differ from the
registry's (a plugin installed, updated or removed), a file is queued to be
detected again unless its name alone still gives the language its record has:
every file with no language (the new plugin's `.tl` file, unchanged on disk,
is in the file table with no record), every file a language's text decides
(shebang, modeline, content markers), every file whose name another language
claims now. Facts are reused by key: a file queued this way is parsed again
only when its language did change. The checkpoint's saved resolutions are not
restored then: a language's resolvers and callbacks shape resolutions without
shaping facts, so the graph resolves anew from the records, once.

**6. Callbacks run.** A `callback` import resolver runs through
`plugin::Registry::call` on the resolving thread's Lua state, within the
plugin budget (100 000 instructions per call by default). One
`plugin::Registry` per workspace holds its installed plugins. A Lua error, an
overrun, or a result that is neither a path nor a list of paths makes the
import unknown — neither resolved nor external — and is counted on the
plugin. Every path a callback names, existing or not, is watched: a file
appearing there re-resolves the import.

Consequences:

- A pinned plugin's Lua runs in `ulsp serve`, sandboxed and budgeted as
  before. Installed plugins load (and hash their store trees) when their
  workspace's languages are first asked for; official plugins still load on
  their own first use (ADR 0021).
- A pin missing from the store, or edited there, makes its workspace
  unavailable until `ulsp plugin install` is run: loud, never partial.
- Two workspaces with different `ulsp.lock` files in one daemon each get their
  own languages; the official ones stay shared between them.

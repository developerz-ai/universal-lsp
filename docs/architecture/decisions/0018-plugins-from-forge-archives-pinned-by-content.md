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

**The lockfile is `ulsp.lock`, version 1, at the workspace root** (TOML subset,
`engine/include/engine/plugin/lockfile.hpp`):

```toml
version = 1

[plugin.toy-lang]
git = "https://example.com/o/toy-lang"
ref = "v1.2.0"
commit = "0123456789abcdef0123456789abcdef01234567"
content = "sha256:<64 hex>"
```

- The table key is the plugin's own `name`. One name, one repository.
- `git` is https (plain http only to a loopback host, as the HTTP client itself
  allows), with no credentials, query or fragment: the value is checked in.
- `content` is the sha256 of the listing `<sha256 of file>  <path>\n` over the
  repository's files in bytewise path order. It is over the extracted files, so
  it survives a forge re-compressing its archives, and it is what makes a
  moved or rewritten ref detectable.
- Version 1 previously held `git` and `commit` only. Nothing wrote it and no
  serving path read it, so `ref` and `content` join version 1 as required keys
  instead of opening a version 2.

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

**Startup is offline.** `plugin::load_locked_plugins(root, store, options)`
lives in `ulsp_engine`, reads only the lockfile and the store, and throws a
`PluginError` naming `ulsp plugin install` when a pin is not in the store.
It does not re-hash the store on each start: the store is the user's own 0700
cache, and `ulsp plugin list` / `ulsp plugin install` re-hash on request and
report `modified`.

**One-way doors named here:** the six `ulsp plugin` verbs and `--root`; the
`ulsp.lock` file name, its version 1 keys and the `content` definition. The
store layout is not a contract.

## Consequences

- No new dependency and no new parser of git's formats. The one new parser of
  untrusted input is a ustar/pax reader that keeps only regular files.
- A project is reproducible from `ulsp.lock` plus either network access once
  (`ulsp plugin install`) or a pre-filled store (CI caches `~/.cache/ulsp/plugins`).
  `ulsp serve` in a sandbox with zero egress loads the same bytes or fails
  naming the command.
- Trust is trust-on-first-use of the forge over TLS, then the content hash. There
  is no author signature: a compromised forge at first install is not detected.
- Only forges with one of the two URL shapes work. Bitbucket and bare
  `git-http-backend` hosts do not; neither do private repositories, because no
  credential is ever read or stored.
- A forge whose archives omit the pax commit id supports commit-id pins only.
- `export-ignore` and `export-subst` attributes shape the archive, so the
  pinned content is the archive's tree, not necessarily the commit's.
- Unreferenced store entries are never collected automatically; they are small,
  and deleting the `plugins` directory is always safe (`ulsp plugin install`
  refills it).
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
- **Re-hashing the store at every startup.** Costs a sha256 implementation inside
  the serving library and time on every start, to defend a directory only its
  owner can write.
- **A registry or short-name index.** Spec §8 defers it; a URL is enough.

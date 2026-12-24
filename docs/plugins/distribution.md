# Installing community plugins

A community plugin is a git repository holding one plugin directory: `plugin.lua`
at its root, query files beside it ([authoring.md](authoring.md)). A project pins
the plugins it uses in a checked-in `ulsp.lock`; `ulsp plugin` fetches them.
Decision record: [ADR 0018](../architecture/decisions/0018-plugins-from-forge-archives-pinned-by-content.md).

Official plugins are compiled into the binary and are never installed or pinned.

`ulsp serve` (and the batch CLI) serves what a project's `ulsp.lock` pins beside the official
languages: [How `ulsp serve` uses them](#how-ulsp-serve-uses-them).

## Commands

```
ulsp plugin install <git-url>[@<ref>]   fetch, validate, pin in ulsp.lock
ulsp plugin install                     fetch what ulsp.lock pins and this machine lacks
ulsp plugin update [<name>]             resolve the pinned refs again
ulsp plugin remove <name>               unpin
ulsp plugin list                        name, ref, commit, installed | missing | modified | refused | unmigrated
ulsp plugin check <dir>                 validate a plugin directory as the daemon loads it
```

Every command but `check` takes `--root <dir>`: the project whose `ulsp.lock` is meant.
Default: [the one the current directory is in](../engine/cli.md#which-repository).
Exit code 0; 1 when `check` finds the plugin invalid; 2 for bad usage; 3 when `ulsp.lock` is
wrong, or missing where it is needed; 4 when a command failed (the network, integrity, a plugin that cannot be
installed).

- `<git-url>` is the repository's https URL, as you would open it in a browser,
  with or without `.git`. No credentials, query or fragment: it is checked in.
- `<ref>` is a tag, a branch or a full commit id. None: the default branch.
- `install <git-url>` on a plugin already pinned from that URL moves the pin to
  the new ref. A name is pinned from one repository; `remove` it first to switch.
- `update` moves a pin only when its ref names a new commit. A pin whose ref is a
  commit id never moves.
- `remove` edits `ulsp.lock` only. The store is shared between projects.

Only `install` and `update` use the network. `ulsp serve` never does.

## What install does

1. GET the forge's tarball of the ref over HTTPS (no `git`, no git protocol):

   | Host                     | URL                                          |
   | ------------------------ | -------------------------------------------- |
   | `gitlab.com`, `gitlab.*` | `<repo>/-/archive/<ref>/<name>-<ref>.tar.gz` |
   | every other host         | `<repo>/archive/<ref>.tar.gz`                |

   The second shape is GitHub's, Gitea's, Forgejo's and Codeberg's. Other forges,
   and private repositories, are not supported.
2. Require a complete archive: every entry whole, and both zero blocks of the
   end-of-archive marker present. A download cut short is refused, never read as a smaller
   plugin. Then read the commit the archive was cut from out of its pax global header (what
   `git get-tar-commit-id` reads). An archive without one is accepted only when
   the ref is a full commit id.
3. Refuse anything but regular files and directories: links, special files,
   paths that leave the tree, a path over 1024 bytes or 32 directories deep,
   more than 2048 files or 64 MiB, and names some
   filesystem cannot keep apart — two files or two directories differing only
   by case (`Docs/a` beside `docs/b`), a trailing
   dot or space, a Windows device name (`NUL`, `aux.scm`, `COM¹`), any of
   `< > : " | ? * \`. Refused on every platform, so a pin means the same files
   everywhere.
4. Load the plugin exactly as the daemon would — schema, rules, grammar, every
   callback.
5. Check the project's whole new set of pins together with the official
   plugins, building the languages `ulsp serve` would: two plugins may not
   claim one name, language id, file name, extension, interpreter or alias.
   Every other pin must already be in the store and match its hash; run
   `ulsp plugin install` first when one is missing. Of another pin whose `engine`
   this ulsp refuses, the command only warns ([below](#pins-for-another-version-of-ulsp)).
6. Hash every store directory a new tree would land on, if one is already
   there: an edited one refuses the whole command.
7. Stage the new `ulsp.lock`, move the files into the store, rename the
   lockfile into place.

A plugin refused at any of steps 1 to 6 changes neither the store nor the
lockfile; that holds for every pin of a multi-pin `install` or `update` too.
Step 7 is one rename per tree and one for the lockfile. If one of them fails
(a full disk, a permission lost mid-command), `ulsp.lock` is still the old
file, and the store may hold the trees already moved: named by their content
hash, referenced by no lockfile, harmless, and found there when the command
runs again.

One command at a time changes a project's `ulsp.lock`: a second one started
meanwhile stops with `another ulsp plugin command is changing …` and changes
nothing. The lease is `.ulsp/plugin.lease` in the project root, beside the
lockfile, so it holds whatever cache directory each command uses; `.ulsp/`
ignores itself in git. `.ulsp` must be a real directory of the project: a
symlink or a file there is refused, and nothing is written through it.

A repository is one pin, however its URL is spelled: a trailing `/` or `.git`
and the case of the host do not make another repository. `install <git-url>` at a commit that is already
pinned refuses an archive whose files differ from the pinned ones, exactly as
`update` does, and refuses a manifest that now carries another name — whatever
that manifest calls itself. `remove` the old pin first to follow a rename.

A URL that is refused is never echoed. The message shows
`<scheme>://<host>/<redacted>` when the text starts with `http(s)://`, holds
no `@` and has a dotted host name, and `<redacted>` alone in every other case.

## `ulsp.lock`

At the project root, beside `ulsp.toml`. Check it in; do not edit it by hand.

```toml
# Written by `ulsp plugin install`. Check it in; do not edit by hand.
version = 2

[plugin.toy-lang]
git = "https://example.com/o/toy-lang"
ref = "v1.2.0"
commit = "0123456789abcdef0123456789abcdef01234567"
content = "sha256:5f0c…"
```

| Key       | Meaning                                                                                 |
| --------- | --------------------------------------------------------------------------------------- |
| table key | the plugin's `name` from its `plugin.lua`                                               |
| `git`     | the repository URL as given to `install`                                                |
| `ref`     | what was asked for; `update` resolves it again                                          |
| `commit`  | the full commit id the ref named at install                                             |
| `content` | `sha256:` + the hash of the exported files (below); what a fetch of this pin must match |

Any other key, a short commit, or a missing key is a `config error` naming the
line. The format is a contract: `version` changes only with a migration.

**The content hash.** Its input is the tree extracted from the forge's archive
of the commit — what `git archive` exports, so files marked `export-ignore` are
not in it and `export-subst` is applied. It is not a hash of a checkout. List
those files in bytewise path order, one line each: `<sha256 of the file's
bytes, hex>`, two spaces, the `/`-separated path, `\n`. `content` is the sha256
of that listing. To reproduce one by hand, hash the output of
`git archive <commit>`, not the working tree.

`commit` and `content` detect different things:

- `commit` detects a ref that moved: `update` sees a new commit id.
- `content` detects exported files that changed: a fetch of an existing pin
  whose files differ is refused.
- A tag moved to another commit that exports the same files, byte for byte,
  changes `commit` and leaves `content` as it was.
- The hash is over the files, not the tarball, so a forge re-compressing its
  archives changes neither.

**Version 1.** Before `ulsp plugin` existed this page's predecessor documented
`version = 1` with `git` and `commit` only. Such a file is still read, but its
pins have nothing to check bytes against, so nothing loads them and `list`
shows them as `unmigrated`. To recover them at their original commits, run
`ulsp plugin install` with no URL once: it fetches each pin at exactly its
`commit`, records the content hash of what the forge served, and rewrites the
file as version 2 with `ref` set to the commit id. Until then `install <url>`,
`update` and `remove` refuse to rewrite the file. A pin whose repository no
longer serves that commit cannot be migrated: delete its table.

## The store, and working offline

Installed plugins live in `<cache>/ulsp/plugins/<content hex>/`
(`$XDG_CACHE_HOME`, else `~/.cache`; `%LOCALAPPDATA%` on Windows), one directory
per content hash, shared by every project that pins the same bytes.

- A fresh clone needs one `ulsp plugin install` with network access. It fetches
  each missing pin by commit id and refuses bytes whose hash is not the pinned
  one.
- With the store filled, nothing fetches: `ulsp plugin install` reports
  `already installed`, and loading reads the lockfile and the store only.
- CI without egress: cache the `plugins` directory, or run
  `ulsp plugin install` in a step that has network access.
- Loading hashes each stored plugin against its pin first and builds the plugin
  from the bytes it hashed. A pin the store lacks is a `plugin error` naming
  `ulsp plugin install`, which fetches it. One whose files were edited is an
  `integrity error`, and `ulsp plugin install` alone refuses it too: the store
  entry is there, with the wrong bytes. Delete that entry first (next point).
  Neither is fetched or repaired on demand.
- `ulsp plugin list` re-hashes each stored plugin and prints `modified` for one
  edited after install. Delete its directory and run `ulsp plugin install`
  again.
- The store is a cache only as long as each forge still serves each pinned
  commit with the pinned files. Before deleting the `plugins` directory, check
  that (`ulsp plugin install` in a scratch `XDG_CACHE_HOME` refetches and
  verifies every pin) or keep a backup: for a repository that was deleted,
  rewritten or made private, the stored tree is the only copy that still
  matches the lockfile.

## How `ulsp serve` uses them

Decision record: the 2026-12-20 amendment of
[ADR 0018](../architecture/decisions/0018-plugins-from-forge-archives-pinned-by-content.md).

- **Per workspace.** Each workspace's languages are the official ones plus
  what its own `ulsp.lock` pins, loaded from the store when the workspace is
  first asked something. Two projects in one daemon, or two folders of one
  editor session, may pin different plugins.
- **A language id of its own.** A plugin's language is its `languages[].id`,
  whatever grammar it borrows: a `starlark` plugin on the Python grammar is
  indexed, cached and named `starlark`, and `.py` files stay Python.
- **Callbacks run.** A `callback` import resolver runs in the daemon, within
  the [budget](authoring.md#budgets); an error or an overrun makes that import
  unknown, never a wrong file.
- **`ulsp.lock` is followed.** After `ulsp plugin install`, `update` or
  `remove`, the next request, document open or save, or background tick sees
  the new lockfile; the index reopens with its languages. Files a newly installed plugin
  claims are extracted then, even ones that never changed. An open editor
  document keeps the languages it was parsed with until it is saved; a
  document opened afterwards gets the new ones.
- **Loud on a bad store.** A pin the store lacks, or whose files were edited,
  makes every request that needs the workspace's index (definitions,
  references, workspace symbols, `ulsp/settle`, the MCP tools that read the
  graph) fail with that error. The syntax requests about an open document
  (document symbols, semantic tokens, folding ranges) still answer, from the
  official languages: that document's plugin language is plain text
  meanwhile. The recovery is the one
  [above](#the-store-and-working-offline): `ulsp plugin install` for a
  missing pin, deleting the edited entry first for a modified one.
  `ulsp doctor` shows it as a failing `plugins` row.

## Pins for another version of ulsp

After an upgrade to another major version, a pinned plugin may ask for the old one
(`engine = ">=0.5"` under 1.0). ulsp never runs it on a guess: the project's index is refused,
with an error that names the pin. `ulsp plugin list` shows each such pin as `refused`, and
`install` and `update` print a warning for it. Move them one at a time, in any order:

- `ulsp plugin update`, when the pinned ref is a branch whose head is made for this version;
- `ulsp plugin install <git-url>@<ref>`, with the tag that is;
- `ulsp plugin remove <name>`, when there is none.

A refused pin holds back no other. It is still fetched and stored as pinned, so a fresh clone
can start from it too; but nothing new is installed, or updated to, that this ulsp would refuse.

## Publishing a plugin

- One repository, one plugin, `plugin.lua` at the root.
- `ulsp plugin check .` before you tag.
- Tag releases (`v1.2.0`). A user who installs `@v1.2.0` gets a commit and a
  content hash in their lockfile; moving the tag later does not move them, and
  their `ulsp plugin update` reports the move.
- `export-ignore` in `.gitattributes` keeps tests and fixtures out of the
  archive, and so out of the installed plugin.
- The grammar is one the engine ships ([authoring.md](authoring.md#which-grammar)): a plugin
  carries no native code.
- `engine = ">=1.0"` keeps it to one major version of ulsp. `ulsp plugin check .` lists what it uses
  that a minor release may change ([stability.md](../engine/stability.md#plugins)).

## Trust

- The first install trusts the forge over TLS. After that the content hash in
  `ulsp.lock` is what every machine checks; there is no author signature.
- A plugin's Lua runs sandboxed and budgeted
  ([authoring.md](authoring.md#what-a-plugin-may-never-do)): no `io`, no `os`
  beyond `clock`, no native libraries, an instruction and a memory cap.

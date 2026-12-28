# Distribution and updates

How people and agents get `ulsp`, how it stays current, and what proves a
download is ours. The decisions and their rejected alternatives are
[ADR 0016](../architecture/decisions/0016-distribution-and-explicit-self-update.md) and, for the
updates nobody asks for, [ADR 0033](../architecture/decisions/0033-ulsp-keeps-itself-up-to-date.md);
how a release is cut is [releasing.md](releasing.md).

## The rule

**Serving never touches the network.** `ulsp serve` in every mode (daemon, shim,
runner) makes no network connection. The only networked code is
`engine/src/update/`, built as `ulsp_update` and linked into the `ulsp`
executable's command dispatch, never into `ulsp_engine`. The
[`no-network`](../../scripts/lint/no-network.ts) guard fails the gate on a socket,
resolver, TLS or HTTP call anywhere else under `engine/`, `analysis/`, `daemon/`
or `cli/` (the daemon's local socket files, `engine/src/daemon/socket*`, are the
one other allowed place). A session that is due an update starts it as a process of its
own and goes on. See [automatic updates](#automatic-updates) for when a check is due.

## Channels

Every channel ships the same release binary. Pick the one that matches how you
manage software; the channel decides how you update.

| Channel         | Install                                                                                               | Update                                                                     |
| --------------- | ----------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------- |
| install script  | `curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh \| sh` | [by itself](#automatic-updates), or `ulsp update`                          |
| PowerShell      | `irm https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.ps1 \| iex`      | by itself, or `ulsp update`                                                |
| npm / npx       | `npx -y @developerz.ai/ulsp@latest serve --mcp --no-daemon` or `npm i -g @developerz.ai/ulsp`         | npx: at each start; else `npm i -g @developerz.ai/ulsp@latest`             |
| Scoop           | `scoop install https://github.com/developerz-ai/universal-lsp/releases/latest/download/ulsp.json`     | `scoop update ulsp`                                                        |
| winget          | `winget install --manifest <dir with the three DeveloperzAI.ulsp*.yaml release assets>`               | `winget upgrade --manifest <dir>` with the new release's three             |
| deb / rpm       | download `ulsp_<ver>_<arch>.deb` / `ulsp-<ver>-1.<arch>.rpm` from the release, install with apt/dnf   | the same again with the new release's: no apt or dnf repository carries it |
| tarball by hand | [releasing.md § Install and verify](releasing.md#install-and-verify)                                  | by itself, or `ulsp update`                                                |
| container       | `docker run --rm -i --network none -v "$PWD:/work:ro" -w /work ghcr.io/developerz-ai/ulsp`            | `docker pull`, or pin `:vX.Y.Z`                                            |

- **install.sh** (POSIX sh) detects `linux-x64`, `linux-arm64`, `darwin-arm64`,
  `darwin-x64`, downloads the tarball and `SHA256SUMS`, refuses a checksum
  mismatch, also checks the minisign signature when `minisign` is installed (and
  says so when it could not), and installs `~/.local/bin/ulsp` (or `--prefix DIR`) once the new
  binary has printed its version there: one this machine cannot run replaces nothing. Each run
  stages under a name of its own, so two at once do not mix. No sudo.
  `--version vX.Y.Z` picks a release; to stay on it, run `ulsp update --auto off` too, which the
  script says. **install.ps1** does the same for `windows-x64` into
  `%LOCALAPPDATA%\Programs\ulsp\bin`, without the signature: it checks the sha256
  only.
- **npm**: `@developerz.ai/ulsp` is a ~1 KB launcher plus one optional dependency
  per platform (`@developerz.ai/ulsp-linux-x64`, `-linux-arm64`, `-darwin-arm64`,
  `-darwin-x64`, `-win32-x64`), each holding the binary; npm installs only the one
  that matches. Published by npm trusted publishing (OIDC, no stored token), with provenance; the one-time bootstrap is [releasing.md § npm bootstrap](releasing.md#npm-bootstrap). This is the zero-setup form for
  MCP client configs. Write `@latest`: by the bare name npx may run the copy it fetched long ago
  ([which npm does](../architecture/decisions/0033-ulsp-keeps-itself-up-to-date.md#decision)).
- **deb and rpm** also put the bash, zsh and fish completions where each shell looks by itself.
- **The container** serves MCP when it is given no arguments; what stands after the image is a
  command line of ulsp's. The batch commands read an index, so keep the cache between two runs:

  ```bash
  ulsp_batch() {
    docker run --rm --network none -v "$PWD:/work:ro" -w /work \
      -v ulsp-cache:/cache -e XDG_CACHE_HOME=/cache ghcr.io/developerz-ai/ulsp "$@"
  }
  ulsp_batch init
  ulsp_batch explore parseConfig
  ```

  From 1.5.0 on `/cache` is where it looks without `-e`, and it runs under any `--user`
  ([the image](releasing.md#the-image)). A volume that an earlier version made there is root's alone, and
  another user gets "cannot create cache directory": `docker volume rm ulsp-cache`, it holds only an index.

- **Scoop** and **winget** manifests are rendered per release over
  `ulsp-windows-x64.zip` and attached to the release; winget-pkgs submission is manual.
- **Homebrew is not a channel yet**: on macOS use the install script. Each release renders
  the formula ([`packaging/homebrew/`](../../packaging/homebrew/ulsp.rb.tmpl)) and attaches it as
  `ulsp.rb`; `brew install developerz-ai/tap/ulsp` works from the release after the tap exists
  ([releasing.md](releasing.md#what-only-the-owner-can-do)). A binary found in a Homebrew
  prefix is left to `brew upgrade`.

## For everyone who works on your repository

A repository can bring ulsp along: an entry in the `.mcp.json` at its root, committed. Agents that
read that file, as Claude Code does, start it for whoever opens the repository, people who have
never heard of ulsp included.

```json
{
  "mcpServers": {
    "ulsp": {
      "type": "stdio",
      "command": "sh",
      "args": [
        "-c",
        "command -v ulsp >/dev/null && exec ulsp serve --mcp; exec $(command -v bunx >/dev/null && echo bunx || echo npx -y) @developerz.ai/ulsp@latest serve --mcp"
      ]
    }
  }
}
```

```bash
ulsp install --project              # writes it; --dry-run shows the diff
ulsp uninstall --project            # takes it out again
ulsp doctor                         # says whether the entry works for people without ulsp
```

What it starts, and the time until the server answers `initialize`, measured on one Linux machine:

| The machine has           | What starts                            | Time                        |
| ------------------------- | -------------------------------------- | --------------------------- |
| `ulsp` on the `PATH`      | that one; no network is needed         | 3 ms                        |
| Bun                       | the newest release from npm, by `bunx` | 0.1 to 0.6 s                |
| Node 18 or later, no Bun  | the same, by `npx`                     | 2.6 s at first, then 0.35 s |
| none of these             | nothing: `npx: not found`, exit 127    | [install ulsp](#channels)   |
| no `ulsp`, and no network | nothing: `bunx` fails, `npx` waits     | [install ulsp](#channels)   |

- **`ulsp` alone as the command** fails for everyone who has not installed it, with nothing said
  about what it is. **`npx` alone** asks the network at each start, also where ulsp is installed,
  and refuses to run in a project whose `package.json` asks for Bun (`devEngines`). `doctor` warns
  of both.
- `install --project` adds the entry last and leaves every other byte of the file. It replaces an
  older one in its place, and keeps what else that holds (`env`): `ulsp` or a path to it, `npx` or
  `bunx` with the package by its bare name or `@latest`, an earlier wording. An entry that starts
  something else, a pinned version or a container, is left alone: the command says so and exits 2.
- `uninstall --project` removes any of those entries, and the file when nothing else is in it.
- Neither keeps a record as [`--client`](#registering-with-an-agent-or-editor) does: git has the
  file's history.
- Claude Code asks each person whether to start the servers of a `.mcp.json`. An entry there goes
  before one of the same name in the person's user configuration.
- Whoever also ran `ulsp install --client claude` has two entries here with different commands, and
  `claude mcp list` warns of "Conflicting scopes". Both start ulsp, and nothing is wrong. `install`
  and `doctor` say so, and which to keep: the one in `.mcp.json`, which everyone has. Your own is
  for repositories without one. The two are not made the same: your own names the binary by its
  path, so it also starts from a program that does not have your shell's `PATH`.
- Cursor reads the same entry from `mcp.json` in `.cursor/`; VS Code from `mcp.json` in `.vscode/`,
  under `servers`. `install --project` writes neither.

### Windows

The entry needs `sh`. Git Bash and WSL have it; an agent started from PowerShell or `cmd` finds none
and the server does not start. On such a machine, once:

```powershell
irm https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.ps1 | iex
claude mcp add --scope local ulsp -- ulsp serve --mcp
```

The second line, run in the repository, is that person's own entry for it. Claude Code takes the
`local` one before the one in `.mcp.json`, which stays as it is.

## Registering with an agent or editor

```bash
ulsp install --client claude      # or codex, cursor, opencode, zed, vscode
ulsp install --client zed --dry-run
ulsp uninstall --client claude
```

`install` adds ulsp's MCP server (`ulsp serve --mcp`, the shared daemon) to the client's
**user** configuration and, where the client reads one, a short instructions
block. The command is this binary's absolute path, or `npx -y @developerz.ai/ulsp@latest`
when npm manages the binary (its path changes with every npm update).

An entry from another version (another binary path, older instructions, `--no-daemon` up
to 0.3.0, npm's without `@latest` up to 1.0.0) is **updated in place** by the same command: `ulsp install --client <name>`,
with `--dry-run` for the diff first. It asks for the proof `uninstall` asks for, so an
entry you edited is left and named; a hook installed with `--hooks` stays and is updated
too, and `--hooks` given later adds it. `uninstall` afterwards still restores the file from before the _first_ install.
Interrupted at any moment, each file holds the old entry or the new one, and the next
`install` or `uninstall` carries on from there. That holds for `--project` too: the new file is
written to the disk beside the old one, and the two swap names in one step. Up to 1.2.0 the old
one was moved away first, and a command killed in that moment left no file. The next `install` or
`uninstall` of either form puts such a file back and says `recovered`; when there is a new one
meanwhile it stays, and the report names where the old one is kept. `ulsp doctor` names both, and fails
while a file is gone. On a filesystem that cannot swap two names (NFS, FAT) the new file is renamed
over the old, which is as safe, but for a save by the client in the moment before.

`ulsp update` ends with a line naming the clients to run that for. It edits nothing. When
it just replaced the binary it names every client set up, since the process that prints
the line is the old version and cannot tell which entries the new one writes differently.

When install or uninstall replaces an existing configuration, it prints the path of
the retained previous file. An editor that already had the file open can still
save to this retained copy. Keep the copy until you have reconciled any pending
editor changes.

| Client     | Config written                                                           | Instructions            |
| ---------- | ------------------------------------------------------------------------ | ----------------------- |
| `claude`   | `~/.claude.json` → `mcpServers.ulsp`                                     | `~/.claude/CLAUDE.md`   |
| `codex`    | `$CODEX_HOME/config.toml` (`~/.codex`) → `[mcp_servers.ulsp]`            | `$CODEX_HOME/AGENTS.md` |
| `cursor`   | `~/.cursor/mcp.json` → `mcpServers.ulsp`                                 | none (add a User Rule)  |
| `opencode` | `~/.config/opencode/opencode.json` → `mcp.ulsp`                          | `…/opencode/AGENTS.md`  |
| `zed`      | `~/.config/zed/settings.json` (`%APPDATA%\Zed`) → `context_servers.ulsp` | none                    |
| `vscode`   | `Code/User/mcp.json` in the OS config dir → `servers.ulsp`               | none                    |

- **Byte-preserving.** Edits are textual: comments, key order and formatting of
  the rest of the file are untouched (JSONC is read as JSONC; CRLF files stay
  CRLF). An entry named `ulsp` that `install` did not write is never overwritten. `uninstall` leaves
  the comments beside the entry.
- **Codex's TOML stays readable.** `install` adds a table, `[mcp_servers.ulsp]`. It refuses, and
  changes nothing, when `config.toml` has that table in any spelling (dotted keys, quotes, inside
  another), cannot be read, or gives `mcp_servers` as an inline table, `mcp_servers = { … }`, which no
  table can be added to: the error then has the entry to add inside the braces by hand.
- **Exact reversal.** `install` records each file's original bytes and the hash
  of what it wrote under `<state>/ulsp/install/<client>/` (`$XDG_STATE_HOME`,
  `~/.local/state`, `%LOCALAPPDATA%`). `uninstall` restores the original byte for
  byte when the file is unchanged since install, removing files and directories
  install created. On a filesystem without creation times it cannot tell them from
  later ones: the file loses only the `ulsp` entry and the directories stay. If the
  client rewrote the file meanwhile (Claude Code does, constantly), it removes only
  the `ulsp` entry and says so. An entry edited since
  install, or one with no install record, is left in place and named, so you can
  remove it by hand. An interrupted install is undone with the same `uninstall`
  command.
- `--dry-run` prints a unified diff of every file and writes nothing.
- **Directories nobody else can change.** `install` replaces a file only where no
  other unprivileged account could swap an entry on the way to it. Each directory
  from `/` down must belong to you or root. One that others may write needs the
  sticky bit. One that its group may write needs it too, unless the group is your
  user private group, which is what a umask of 0002 expects: your primary group,
  no other account's, without other members. A closed directory above (a home of
  mode 700) changes nothing: another account may already be inside. A refusal
  names the directory, its mode and the `chmod` to run.
  `ulsp` learns who is in a group from `/etc/passwd` and `/etc/group` alone. It
  refuses a group-writable directory when `/etc/nsswitch.conf` names another source
  of accounts (`ldap`, `winbind`, `sss` where sssd serves, `systemd` where a userdb
  directory or systemd-homed holds records), and always on macOS.
  It cannot see a login session that still has a group its account has since lost.
- **Modes.** `ulsp` creates the directories of its own state (records, locks,
  recoveries, and a missing `~/.local/state` above them) with mode 700. It creates
  a client's configuration directory with your umask, as the client would, and
  changes the mode of no directory that exists.

## `ulsp update`

```bash
ulsp update --check            # is there a newer release? changes nothing
ulsp update                    # newest stable release
ulsp update --channel beta     # include prereleases
ulsp update --version X.Y.Z    # exactly that one (downgrades allowed)
ulsp update --dry-run          # download and verify, replace nothing
ulsp update --rollback         # swap back; run again to undo the rollback
ulsp update --auto off         # only when you ask; `on` is the default
```

This verb was `ulsp self-update` in 0.2.1 and earlier, and the "Update with"
column above means that spelling for such a binary: it does not know
`ulsp update`, so upgrade it with `ulsp self-update` once. A `--rollback` that
puts a 0.2.1-or-earlier binary back brings the old spelling back with it. Newer
binaries have no alias: `ulsp self-update` exits 2 with "`self-update` is now
`ulsp update`" and runs nothing.
`ulsp plugin update` is a different command: it resolves the refs pinned in
`ulsp.lock` again, never the binary.

What it does, refusing at the first failure and leaving the installed binary
untouched:

1. Lists releases from the GitHub API (`v*` tags only; `graph-lite-v*` releases
   and drafts are ignored) and picks by channel or pin.
2. Downloads `SHA256SUMS` and `SHA256SUMS.minisig`, and verifies the minisign
   signature against the public key compiled into the binary
   ([`packaging/minisign.pub`](../../packaging/minisign.pub)). Only prehashed
   (`ED`) signatures are accepted, and only one whose signed comment names this
   release: an older release's files under a newer tag are refused.
3. Downloads `ulsp-<target>.tar.gz` and checks its sha256 against the signed list.
4. Inflates it and extracts exactly `ulsp-<target>/bin/ulsp[.exe]`.
5. Writes it beside the installed one and runs it once, as `--version`, for at most 30 seconds: a
   processor or a system too old for the release shows here. Unless it prints the release's
   version it is removed, and the error says how it ended.
6. Replaces the binary atomically: written beside it and synced, the old one kept
   as `.ulsp.previous` (hard link on POSIX; on Windows the running image is renamed
   aside, which Windows allows), then renamed into place.

HTTPS goes through vendored mbedTLS with the OS trust store (`SSL_CERT_FILE`
overrides), and a redirect out of it is refused. TLS is not what makes the update safe; the signature is.

`--rollback` runs the previous binary once too, before it swaps the two: one that does not start or
prints no version is not put back.

A binary that a package manager owns (npm, Homebrew, Scoop, winget, or a distro
package under `/usr`) refuses to replace itself and prints the command that updates it. For
winget and a distro package, which no repository carries yet, it looks up the release first and
names its files: the `.deb` and the `.rpm` for this CPU, or the page with the three manifests.
A running daemon is not signalled: the next client to connect runs the new
binary, and the version handshake (ADR 0013) drains the old daemon and respawns. An agent's open
session [goes on](daemon.md#a-session-outlives-its-daemon) at the new version when its daemon goes.

While one ulsp updates, another that is asked to refuses: the lock on it goes with its holder,
however that ends.

### Automatic updates

A ulsp that owns its binary runs `ulsp update` by itself. When an agent or an editor connects
through the shared daemon and a check is due (normally once per 24 hours), the session starts
`ulsp update --auto=run` as a process of its own and goes on. The updater asks GitHub for the list
of releases and takes the newest that is

- stable, of the same major version and newer than this one (a new major version is only
  reported: `ulsp doctor`);
- public for 24 hours: one that turns out bad is [pulled](releasing.md#a-bad-release) before it spreads.

It is verified, run once and put in place as [above](#ulsp-update), and is what the next session
starts. The daemon that runs serves its sessions, and an agent's goes on when it stops
([daemon.md](daemon.md#a-session-outlives-its-daemon)).

It never happens

- for a binary that npm, Homebrew, Scoop, winget or a distro package owns, one in a directory that is
  called by a version (`…/ulsp/1.0.0/bin/ulsp`, as mise and asdf keep them), one in a container
  (Docker, Podman, or a file on an overlay), one this user may not write, or a development build;
- from `ulsp serve --no-daemon`, nor from any other command;
- when `CI`, `DO_NOT_TRACK` or `ULSP_NO_UPDATE_CHECK` is set;
- after `ulsp update --auto off`, until `ulsp update --auto on`.

What you choose stands:

| After                         | Automatic updates                                                                                                                      |
| ----------------------------- | -------------------------------------------------------------------------------------------------------------------------------------- |
| `ulsp update --rollback`      | skip the version you came back from, until there is a newer one. 1.0.0 and older have none: put back, they wait for your `ulsp update` |
| `ulsp update --version X.Y.Z` | stay off until `ulsp update` without `--version`, or `ulsp update --auto on`                                                           |

**Windows sharing violation.** Only the detached updater waits, and only for a bounded time.
If sharing still blocks replacement, the old binary stays in place and the next eligible session
can retry without waiting 24 hours. The session probes the target without waiting. If it is still
busy, the session starts no updater, sends no release request and leaves the retry for a later
session. This exception applies only to a confirmed Windows sharing violation, not a permissions
denial, an ordinary network or install failure, or an interrupted check.

`ulsp doctor` and `ulsp daemon status` show whether automatic updates are enabled, the last release
request time and outcome, and the last automatic install. Doctor probes without waiting or making
a network request. Doctor and the daemon log distinguish why an update stopped:

- A policy hold names the rule that prevented installation, such as `--auto off` or a version pin.
- Unreadable update state means the settings could not be read. The updater leaves malformed state
  intact and does not install.
- An unreadable installed binary timestamp means the updater could not compare timestamps.
- A changed installed binary timestamp means two successful reads returned different values. It
  does not say who or what changed it.
- Windows sharing contention is reported as busy, not as a permissions denial.

None of these stops replaces the binary. The client gets no update message and does not wait.

What you chose and when it last looked is in `<state>/ulsp/update.json`. 1.0.0 reads the file too, and
forgets what it does not know when it writes it: after `ulsp update --notice` there, `--auto off` has to be
said again. A file that is damaged stops automatic updates, as it may say `off`; `ulsp doctor` names it.

### The update notice

For an install that something else updates; one that updates itself prints none. Off by default.
`ulsp update --notice on` turns on a one-line stderr notice ("vX.Y.Z is available") after
interactive commands (`--version`, `help`, `install`, `uninstall`). It never runs from `serve`, never when stderr is not a
terminal, never when `CI`, `DO_NOT_TRACK` or `ULSP_NO_UPDATE_CHECK` is set, and at
most once per 24 hours, automatic updates counted. The notice uses the last release request time,
not the automatic updater's retry flag. The setting lives in `<state>/ulsp/update.json`.

## Verifying by hand

```bash
base=https://github.com/developerz-ai/universal-lsp/releases/download/vX.Y.Z
curl -fsSLO "$base/SHA256SUMS" -O "$base/SHA256SUMS.minisig"
minisign -Vm SHA256SUMS -p packaging/minisign.pub
```

The cosign bundle and GitHub attestation checks in
[releasing.md](releasing.md#install-and-verify) still apply and prove the same
release from the workflow's identity rather than from the key.

## The signing key

`packaging/minisign.pub` is compiled into every binary; the `sign` job holds the
secret half as `ULSP_MINISIGN_KEY` and checks its signature against this file
before anything is published. Rotating the key means: generate a new pair
(`minisign -G -W`), replace the file and the secret in the same release. Binaries
built before the rotation cannot verify releases after it, so their users
reinstall once through any channel. Keep the secret backed up offline.

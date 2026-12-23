# Distribution and updates

How people and agents get `ulsp`, how it stays current, and what proves a
download is ours. The decision and its rejected alternatives are
[ADR 0016](../architecture/decisions/0016-distribution-and-explicit-self-update.md);
how a release is cut is [releasing.md](releasing.md).

## The rule

**Serving never touches the network.** `ulsp serve` in every mode (daemon, shim,
runner) makes no network connection. The only networked code is
`engine/src/update/`, built as `ulsp_update` and linked into the `ulsp`
executable's command dispatch, never into `ulsp_engine`. The
[`no-network`](../../scripts/lint/no-network.ts) guard fails the gate on a socket,
resolver, TLS or HTTP call anywhere else under `engine/`, `analysis/`, `daemon/`
or `cli/` (the daemon's local socket files, `engine/src/daemon/socket*`, are the
one other allowed place). Updating is a command a person runs.

## Channels

Every channel ships the same release binary. Pick the one that matches how you
manage software; the channel decides how you update.

| Channel         | Install                                                                                               | Update                                                                     |
| --------------- | ----------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------- |
| install script  | `curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh \| sh` | `ulsp update`                                                              |
| PowerShell      | `irm https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.ps1 \| iex`      | `ulsp update`                                                              |
| npm / npx       | `npx -y @developerz.ai/ulsp serve --mcp --no-daemon` or `npm i -g @developerz.ai/ulsp`                | `npm i -g @developerz.ai/ulsp@latest`                                      |
| Scoop           | `scoop install https://github.com/developerz-ai/universal-lsp/releases/latest/download/ulsp.json`     | `scoop update ulsp`                                                        |
| winget          | `winget install --manifest <dir with the three DeveloperzAI.ulsp*.yaml release assets>`               | `winget upgrade --manifest <dir>` with the new release's three             |
| deb / rpm       | download `ulsp_<ver>_<arch>.deb` / `ulsp-<ver>-1.<arch>.rpm` from the release, install with apt/dnf   | the same again with the new release's: no apt or dnf repository carries it |
| tarball by hand | [releasing.md § Install and verify](releasing.md#install-and-verify)                                  | `ulsp update`                                                              |
| container       | `docker run --rm -i --network none -v "$PWD:/work:ro" -w /work ghcr.io/developerz-ai/ulsp`            | `docker pull`, or pin `:vX.Y.Z`                                            |

- **install.sh** (POSIX sh) detects `linux-x64`, `linux-arm64`, `darwin-arm64`,
  `darwin-x64`, downloads the tarball and `SHA256SUMS`, refuses a checksum
  mismatch, also checks the minisign signature when `minisign` is installed (and
  says so when it could not), and installs `~/.local/bin/ulsp` (or `--prefix DIR`) once the new
  binary has printed its version there: one this machine cannot run replaces nothing. No sudo.
  Pin with `--version vX.Y.Z`. **install.ps1** does the same for `windows-x64` into
  `%LOCALAPPDATA%\Programs\ulsp\bin`, without the signature: it checks the sha256
  only.
- **npm**: `@developerz.ai/ulsp` is a ~1 KB launcher plus one optional dependency
  per platform (`@developerz.ai/ulsp-linux-x64`, `-linux-arm64`, `-darwin-arm64`,
  `-darwin-x64`, `-win32-x64`), each holding the binary; npm installs only the one
  that matches. Published by npm trusted publishing (OIDC, no stored token), with provenance; the one-time bootstrap is [releasing.md § npm bootstrap](releasing.md#npm-bootstrap). This is the zero-setup form for
  MCP client configs.
- **Scoop** and **winget** manifests are rendered per release over
  `ulsp-windows-x64.zip` and attached to the release; winget-pkgs submission is manual.
- **Homebrew is not a channel yet**: on macOS use the install script. Each release renders
  the formula ([`packaging/homebrew/`](../../packaging/homebrew/ulsp.rb.tmpl)) and attaches it as
  `ulsp.rb`; `brew install developerz-ai/tap/ulsp` works from the release after the tap exists
  ([releasing.md](releasing.md#what-only-the-owner-can-do)). A binary found in a Homebrew
  prefix is left to `brew upgrade`.

## Registering with an agent or editor

```bash
ulsp install --client claude      # or codex, cursor, opencode, zed, vscode
ulsp install --client zed --dry-run
ulsp uninstall --client claude
```

`install` adds ulsp's MCP server (`ulsp serve --mcp`, the shared daemon) to the client's
**user** configuration and, where the client reads one, a short instructions
block. The command is this binary's absolute path, or `npx -y @developerz.ai/ulsp`
when npm manages the binary (its path changes with every npm update).

An entry from another version (another binary path, older instructions, `--no-daemon` up
to 0.3.0) is **updated in place** by the same command: `ulsp install --client <name>`,
with `--dry-run` for the diff first. It asks for the proof `uninstall` asks for, so an
entry you edited is left and named; a hook installed with `--hooks` stays and is updated
too. `uninstall` afterwards still restores the file from before the _first_ install.
Interrupted at any moment, each file holds the old entry or the new one, and the next
`install` or `uninstall` carries on from there.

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
  CRLF). An entry named `ulsp` that `install` did not write is never overwritten.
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

A binary that a package manager owns (npm, Homebrew, Scoop, winget, or a distro
package under `/usr`) refuses to replace itself and prints the command that updates it. For
winget and a distro package, which no repository carries yet, it looks up the release first and
names its files: the `.deb` and the `.rpm` for this CPU, or the page with the three manifests.
A running daemon is not signalled: the next client to connect runs the new
binary, and the version handshake (ADR 0013) drains the old daemon and respawns.

### The update notice

Off by default. `ulsp update --notice on` turns on a one-line stderr notice
("vX.Y.Z is available") after interactive commands (`--version`, `help`,
`install`, `uninstall`). It never runs from `serve`, never when stderr is not a
terminal, never when `CI`, `DO_NOT_TRACK` or `ULSP_NO_UPDATE_CHECK` is set, and at
most once per 24 hours. The setting lives in `<state>/ulsp/update.json`.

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

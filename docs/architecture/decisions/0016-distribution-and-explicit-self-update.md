# 0016 — Distribution channels and explicit self-update

**Status:** Accepted, amended by [0033](0033-ulsp-keeps-itself-up-to-date.md): an install that owns
its binary updates itself
**Date:** 2026-12-07

> **Amended 2026-12-15: the verb is `ulsp update`.** Same command, same flags,
> same guarantees; only the name a user types changed. Read every
> `ulsp self-update` below as `ulsp update`. There is no alias: `ulsp self-update`
> exits 2 with a one-line error naming the replacement. `ulsp plugin update`
> ([0018](0018-plugins-from-forge-archives-pinned-by-content.md)) is a different
> command and is unchanged. Current usage: [distribution.md](../../engine/distribution.md#ulsp-update).

## Context

- A release ([releasing.md](../../engine/releasing.md)) is five static tarballs,
  `SHA256SUMS`, a CycloneDX SBOM, a cosign keyless bundle and GitHub attestations.
  Users reach it today only by a hand-typed `curl | tar`.
- The audiences differ: agents and CI pin a version and want one command
  (`npx`, a container, `install.sh`); humans want their package manager
  (Homebrew, Scoop, winget, apt/dnf) and an easy upgrade.
- Doctrine: no external process ([0003](0003-no-external-language-servers.md)), no
  network egress from a serving process, no telemetry
  ([0013](0013-process-modes-daemon-and-runner.md)). Runner mode in CI and
  sandboxes must be provably offline.
- A self-updating binary is a remote-code-execution channel by construction: it
  replaces itself with bytes from the network. Whatever authenticates those bytes
  _is_ the security of every install.
- GitHub serves releases over HTTPS only. The Linux binary is fully static against
  musl: there is no system TLS library to borrow.

## Decision

**Serving never touches the network.** `ulsp serve` (daemon, shim, runner) performs
no network I/O, ever. Network code lives only in `engine/src/update/`, which builds
as its own library (`ulsp_update`) linked into the `ulsp` executable's command
dispatch and **never into `ulsp_engine`**, the library every serving path runs
from. The `no-network` guard (`scripts/lint/no-network.ts`) flags socket, resolver,
TLS and HTTP APIs anywhere else under `engine/`, `analysis/`, `daemon/`, `cli/`,
except the daemon's local-socket files (`engine/src/daemon/socket*`). This amends
0013's "no networking code in the binary" to "none outside the update command".

**Updating is an explicit user command.** — amended by [0033](0033-ulsp-keeps-itself-up-to-date.md):
it is one, and an install that no package manager owns also runs it by itself, once a day, as a
process of its own.

```
ulsp self-update [--version X.Y.Z] [--channel stable|beta] [--check] [--dry-run]
ulsp self-update --rollback
ulsp self-update --notice on|off
```

- `stable` is GitHub's latest non-prerelease; `beta` is the newest release
  including prereleases; `--version` pins one. `--check` reports and changes
  nothing; `--dry-run` downloads and verifies everything and replaces nothing.
- **Verification, in order, each refusing on failure:** the minisign signature of
  `SHA256SUMS` against the public key compiled into the binary
  (`packaging/minisign.pub`); the tarball's sha256 against the signed
  `SHA256SUMS`; the tarball holds exactly one `bin/ulsp[.exe]`; the extracted
  binary is not empty. TLS protects privacy, not authenticity: a hostile mirror
  or a broken CA cannot get an unsigned byte installed.
- **Replacement is atomic.** POSIX: write beside the target, `fsync`, hard-link
  the current binary to `.ulsp.previous`, `rename` the new one over the target,
  `fsync` the directory. Windows cannot overwrite a running image but can rename
  it: rename the target to `.ulsp.previous.exe`, then `MoveFileEx` the new one in.
  `--rollback` swaps the two, so a second rollback undoes the first.
- **Managed installs are refused**, with the manager's own command: npm
  (`node_modules`), Homebrew (`Cellar`), Scoop, winget, and a distro package under
  `/usr` (not `/usr/local`). Two updaters fighting over one file is a bug report
  generator.
- **A running daemon is not signalled.** The next shim to connect is the new
  binary; the version handshake (0013) drains the old daemon and respawns.

**The update notice is opt-in and narrow** (since 0033: for installs that do not update
themselves). Off by default. When turned on with
`ulsp self-update --notice on`, a one-line "vX.Y.Z is available" goes to stderr
from interactive CLI commands only: never from `serve` in any mode, never when
stderr is not a terminal, never when `CI`, `DO_NOT_TRACK` or
`ULSP_NO_UPDATE_CHECK` is set, and at most once per 24 hours (the timestamp is
recorded before the request, so an offline box does not retry every command).

**Transport: vendored mbedTLS 3.6 LTS plus a small HTTP/1.1 GET client written
here** (`engine/src/update/http.cpp`): `https://` only, except plain `http://` to
a loopback address so tests can run a fixture server; ≤ 5 redirects; Content-Length
and chunked bodies; a size cap; connect and read timeouts. Trust roots come from
the OS (`SSL_CERT_FILE`, then the usual PEM bundle paths on Linux and macOS, the
`ROOT` system store on Windows). One code path on every platform.

**Signatures: minisign (Ed25519 over BLAKE2b-512), verified by vendored
Monocypher.** `release.yml`'s `sign` job signs `SHA256SUMS` with the key in the
`ULSP_MINISIGN_KEY` secret and attaches `SHA256SUMS.minisig`; a release without it
fails. The cosign bundle and the GitHub attestation stay, for people and auditors.

**Archives: vendored tinf (gzip inflate, ~600 lines) plus a ustar reader.** Decompression
runs only on bytes whose checksum is already verified.

**Channels.** Every channel ships the same signed tarball contents:

| Channel               | Shape                                                                                      | Updated by                   |
| --------------------- | ------------------------------------------------------------------------------------------ | ---------------------------- |
| GitHub release        | `ulsp-<target>.tar.gz`, `ulsp-windows-x64.zip`, `SHA256SUMS`, `.minisig`, cosign bundle    | `ulsp self-update`           |
| `install.sh` / `.ps1` | release assets; download + sha256-check a release archive into `~/.local/bin` (no sudo)    | `ulsp self-update`           |
| npm                   | `@developerz.ai/ulsp` + one optional package per platform holding the binary               | `npm i -g` / `npx -y`        |
| Homebrew              | a formula over the release tarballs, which the `homebrew-tap` repository fetches by itself | `brew upgrade`               |
| Scoop, winget         | manifests over `ulsp-windows-x64.zip`, generated per release and attached to it            | `scoop update` / `winget`    |
| deb, rpm              | `nfpm` packages of the release binary, attached to the release (and so in `SHA256SUMS`)    | the distro's package manager |
| GHCR image            | `scratch` + binary ([releasing.md](../../engine/releasing.md))                             | a new tag                    |

## Consequences

- The serving library cannot reach the network even by accident: it does not link
  TLS, and the guard fails the gate on a socket call outside the two allowed
  places. CI and sandboxes keep their zero-egress guarantee.
- Three vendored dependencies join 0011's table: mbedTLS (Apache-2.0), Monocypher
  (BSD-2-Clause / CC0), tinf (Zlib), linked into `ulsp_update` only. Build time
  grows by one C library compiled once per preset (ccache).
- The release signing key is long-lived. Losing the secret means a new key in the
  next release, and binaries from before the rotation cannot self-update past it:
  those users reinstall through any channel. Accepted over a second, unused key
  embedded "just in case".
- Package-managed users update through their manager; `self-update` tells them
  how instead of fighting it.
- A release cannot ship unsigned: `sign` fails without `ULSP_MINISIGN_KEY`. npm is
  published by trusted publishing and the Homebrew tap reads our release page, so no
  other channel has a key that could be absent or expire.

## Alternatives rejected

- **Automatic background updates, or a check from `serve`.** The first half is overruled by
  [0033](0033-ulsp-keeps-itself-up-to-date.md), which keeps the two reasons given here: the serving
  process makes no connection, and CI and sandboxes ask nobody. Network egress from a
  serving process breaks 0013's sandbox contract and makes a CI lane depend on
  GitHub's availability. Updates are a decision, so they are a command.
- **Shelling out to `curl`/`tar`/`cosign`.** A subprocess, banned by 0003, and the
  tool may be absent — exactly the failure the product exists to avoid.
- **cpp-httplib + OpenSSL.** OpenSSL static against musl is a far larger build and
  attack surface than mbedTLS for one GET client; httplib adds a server we do not
  want in the binary.
- **libcurl.** Still needs a TLS backend; a large dependency for one verb.
- **OS HTTP stacks (WinHTTP, NSURLSession).** Three code paths, and Linux has none.
- **BearSSL.** No TLS 1.3, and upstream is effectively dormant.
- **Verifying the cosign/Sigstore bundle in the binary.** Needs the Fulcio and
  Rekor trust roots, which rotate through TUF (itself a network fetch), plus X.509
  extension parsing and inclusion proofs. The bundle stays for humans;
  the binary verifies a key it carries.
- **Trusting TLS alone.** Any CA mis-issuance or compromised mirror would install
  arbitrary code.
- **An update notice on by default.** That is a phone-home with extra steps; 0013
  says no telemetry, and an unasked-for request is one. (0033 makes that request, for more than a
  line of text, and says exactly what is in it.)

## Amendment 2026-12-22 — the new binary is run before it replaces the old

Signature, checksum and archive prove whose bytes these are, not that they run: a release may need
a newer processor or macOS than this machine has. Replaced by one that does not start, a user had
no ulsp left, and no `--rollback` either, since that runs through the binary in place.

- Between verification and replacement `ulsp update` runs the staged binary as `--version` and
  installs it only if it exits 0 and prints the release's version. It has 30 seconds, an empty
  stdin, no terminal and no handle of the updating process. Refused, everything is as it was, the
  binary kept for `--rollback` included.
- This is a process start, so [0003](0003-no-external-language-servers.md)'s guard pins a second
  file, `engine/src/update/start_check.cpp`. It runs only the bytes just verified, as this user,
  who was about to run them.
- What this release's `--version` prints is therefore read by the updaters of every release before
  it: the bare version on the first line of stdout, exit 0, and no more is asked. It is stable
  (`docs/engine/stability.md`).
- Rejected: declaring the minimum in the release's metadata and comparing. It repeats by hand what
  the binary knows, says nothing of a build that is broken, and old updaters would not read it.
- `--dry-run` does not run it: it replaces and writes nothing.

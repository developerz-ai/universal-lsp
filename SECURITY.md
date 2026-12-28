# Security policy

ulsp and graph-lite are maintained by [developerz.ai](https://www.developerz.ai).

## Reporting a vulnerability

**Do not open a public issue.** Use GitHub's private vulnerability reporting on
this repository (Security → Report a vulnerability), which reaches the maintainers
directly.

Include: what you did, what happened, what you expected, and the smallest input
that reproduces it. A file that triggers it is worth more than a paragraph
describing one.

`ulsp report` collects the build, the crash and its stack without your source or file
names ([what is in it](docs/engine/crash-reports.md)). If the crash could be a
vulnerability, attach that file to the private report, not to an issue.

Expect an acknowledgement within a few days. We will tell you what we found, what
we are doing, and when — and credit you in the release notes unless you would
rather we did not.

## Scope

The threat model is **local input, not remote traffic**: the engine reads source files, plugin
rule files, Git metadata and its own index from the machine it runs on, and answers a client on
that machine. Two parties are not trusted: whoever wrote the repository, and another user of the
same machine.

Most interesting to us:

| Area                       | Why it matters                                                                                                                                                                                                             |
| -------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Persistence (`graph-lite`) | A malformed or truncated store must be refused, never read as plausible-but-wrong data. Silent corruption is the worst failure mode here.                                                                                  |
| Protocol decoding          | Untrusted JSON-RPC framing and offsets. An out-of-bounds read from a crafted `Position` is in scope.                                                                                                                       |
| Text handling              | Offset arithmetic on arbitrary UTF-8, including astral-plane and malformed sequences.                                                                                                                                      |
| Lua plugin execution       | A plugin is code, and installing one is a trust decision. But a plugin must not be able to hang the daemon indefinitely, or reach a file, a process or the network: if it can, that is a bug in the budget or the sandbox. |
| The daemon socket          | A local socket (a named pipe on Windows) only its owner can open, never a network port. Anything that changes that is a vulnerability, not a feature.                                                                      |
| Update and install         | A binary or a plugin that is accepted without its proof: the signature and checksum of a release, the commit and content hash of a plugin. A file outside the ones named being written.                                    |
| Text shown to an agent     | A name, a path or a comment from an indexed repository that is presented as an instruction rather than as data.                                                                                                            |

### A repository you do not trust

Opening one runs nothing from it:

- No code. Plugins come from your own store: `ulsp.lock` only chooses among those you installed,
  by content hash, and a missing one is named, never fetched. git and the build tools are never run.
- Nothing outside it is read or written on its behalf. A symbolic link in it is not followed,
  neither when it is indexed nor when it is shown or edited, also when a directory becomes a link
  later. The exceptions are git's own, read and never shown: the directory a `.git` file names, and
  the ignore file that `core.excludesFile` names.
- It cannot take the daemon down. A file is parsed for at most 10 s of processor time, its
  references are looked up for at most 10 s more, and an answer reads it again for at most 2 s. Its
  nesting overflows no stack, and a configuration file has a size limit. A repository of many files
  made to be slow is still slow, and its workers are shared with your other workspaces.
- It cannot speak for ulsp: [what an agent is shown](docs/engine/mcp.md#text-from-the-repository).

### Another user of the machine

The socket, the cache, the log and the crash files are in directories only you can open. ulsp
refuses one that belongs to somebody else or is a link, so a directory made ahead of you in a shared
`/tmp` is an error, not a daemon that answers. The cache is trusted because it is yours: its
checksums detect damage, not forgery. `--base <dir>` trusts the snapshot it names in the same way:
name only one that you or your CI made.

Out of scope: a plugin you deliberately installed doing something you told it to;
resource exhaustion from a genuinely enormous input where the engine degrades
loudly rather than silently.

## The network

`ulsp serve` in every mode, the daemon and every command that answers a question make **no**
network connection: `docker run --network none` is a supported way to run it. The build fails
when networked code appears outside `engine/src/update/` (`scripts/lint/no-network.ts`).

These connect, over HTTPS, and nothing else does:

| Command                                                                                   | Connects to                                                  | Proof required of what comes back                                                             |
| ----------------------------------------------------------------------------------------- | ------------------------------------------------------------ | --------------------------------------------------------------------------------------------- |
| `ulsp update` (and `--check`, `--version`)                                                | the GitHub API and this repository's releases                | minisign signature of that very release, by the key in the binary, then sha256                |
| `ulsp plugin install`, `ulsp plugin update`                                               | the forge in the plugin's URL                                | the commit and content hash pinned in `ulsp.lock`, once there                                 |
| `ulsp update --auto=run`, a process of its own that a session starts, normally once a day | as `ulsp update`                                             | the same as `ulsp update`, and the release is a day old, stable and of the same major version |
| an interactive command, at most once a day                                                | the GitHub API, only after you ran `ulsp update --notice on` | nothing is installed: it prints that a release exists                                         |

The third is the only one you did not ask for. `ulsp` starts it when an agent or an editor connects
through the shared daemon, and only where it owns its binary: not from npm or another package manager,
not in a container, not where your user cannot write it. A confirmed Windows sharing violation can
allow an [early retry at the next eligible session](docs/engine/distribution.md#automatic-updates),
not an ordinary network or install failure. **Turn it off** with `ulsp update --auto off`,
or set `CI`, `DO_NOT_TRACK` or `ULSP_NO_UPDATE_CHECK`; `ulsp serve --no-daemon` never starts it.
`ulsp doctor` says whether it is on, and what it did last. The detached updater sends
`GET /repos/developerz-ai/universal-lsp/releases?per_page=20` with `User-Agent: ulsp/<version>`, and
fetches the files of the release it installs: GitHub learns your address, your version and platform and
the time, and we learn nothing ([ADR 0033](docs/architecture/decisions/0033-ulsp-keeps-itself-up-to-date.md)).

The first install is less proven than an update: `install.sh` checks the sha256 over HTTPS, and the
signature only when `minisign` is installed (it says which); `install.ps1` checks the sha256 only.
[Verifying by hand](docs/engine/distribution.md#verifying-by-hand) needs neither script.

None of them sends your code, names or paths. There is no telemetry; `ulsp report` writes a file
and sends nothing.

## Supported versions

| Version                                  | Security fixes               |
| ---------------------------------------- | ---------------------------- |
| the latest minor release of ulsp         | yes, as a new patch or minor |
| any older one, and 0.x once 1.0.0 is out | no: `ulsp update`            |
| graph-lite, latest release               | yes                          |

The policy behind it: [stability.md](docs/engine/stability.md#support).

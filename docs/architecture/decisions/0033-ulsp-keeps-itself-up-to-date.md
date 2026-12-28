# 0033 — ulsp keeps itself up to date

**Status:** Accepted, amends [0016](0016-distribution-and-explicit-self-update.md)
**Date:** 2026-12-25

## Context

- `ulsp update` is complete and safe (signature, checksum, start check, atomic replacement,
  `--rollback`), and ran only when a person typed it. [0016](0016-distribution-and-explicit-self-update.md)
  rejected anything else: "updates are a decision, so they are a command".
- Nobody types it. Agents start ulsp, people do not see it, and the notice is off by default. An
  install by script stays at the version of the day it was made, with the bugs and the holes that
  were fixed since; only the latest minor release gets fixes ([stability.md](../../engine/stability.md#support)).
- The owner's decision: users are not to deal with updates.
- What made 0016 careful still holds. A process that serves must be provably offline. CI and
  sandboxes must not depend on GitHub. A program that replaces itself is a remote code execution
  channel, and one that does it unasked reaches everybody at once.

## Decision

**A ulsp that owns its binary updates it by itself.** On by default; `ulsp update --auto off`
turns it off.

1. **The serving process still opens no connection.** When the shim's session with the daemon is
   open, it reads its state file; if a check is due it starts `ulsp update --auto=run`, detached,
   through the seam that starts the daemon (`engine/src/daemon/spawn.cpp`), and goes on. All
   network code stays in `engine/src/update/`, which `ulsp_engine` does not link; the `no-network`
   guard is as strict as it was, and `no-subprocess` pins no further file.
2. **Which one.** A release build, no package manager's, not in a container nor in the directory
   of one version (mise, asdf), whose file and directory this user may write. Never when `CI`,
   `DO_NOT_TRACK` or `ULSP_NO_UPDATE_CHECK` is set. Only from a session through the daemon: not
   from `serve --no-daemon` (CI, sandboxes, hosts that verify the binary's digest), and not from
   any other command.
3. **How often.** Normally one release-list request per 24 hours per user, counted with the
   notice's. Write the request time before HTTP, so a failed or killed check keeps its throttle.
   One updater at a time: the system releases the update lock with its holder, and a person's
   `ulsp update` takes the same lock. Only the detached updater waits on a confirmed Windows
   sharing violation (`ERROR_SHARING_VIOLATION`). It keeps the update lock, not the state-file lock,
   during the bounded wait and rechecks policy and the target after waiting. If confirmed sharing
   contention stops the updater, the next eligible session may bypass the automatic interval alone.
   The session's probe does not wait or start an updater while the target is busy. The updater
   consumes the retry when it records the next request time, before HTTP.
4. **What.** The newest stable release of the same major version that was published at least 24
   hours ago. Never a prerelease, an older version or a new major version. A new major version
   is only reported. Retry does not change signature and checksum verification, the staged start
   check, or rollback.
5. **A person's choice wins.** After `--rollback`, the version rolled back from is skipped until
   there is a newer one. After `--version X.Y.Z` automatic updates stay off until `ulsp update`
   without `--version`, or `--auto on`. Both commands say so. The updater checks policy and the
   installed binary's timestamp again before replacing it, and stops if state or timestamp cannot
   be read or the timestamp differs. It leaves malformed state intact.
6. **Nothing is restarted.** The next session starts the new binary, and the version handshake
   ([0013](0013-process-modes-daemon-and-runner.md)) drains the old daemon, which serves its own
   sessions to their end. Under a service manager it leaves them to the new one
   ([0015](0015-lazy-workspaces-and-cross-process-sharing.md#amendment-2026-12-25-an-mcp-session-outlives-its-daemon)).
7. **It says what it did.** `ulsp doctor` and `ulsp daemon status`: on or off and why, the last
   request time and result, the last automatic update. Doctor and the daemon log distinguish a
   policy hold, unreadable update state, an unreadable binary timestamp and a confirmed difference
   between two timestamp reads. The last proves only that the timestamps differ, not that anyone
   changed the binary's contents. Sharing contention is reported as busy, not denied. Doctor does
   not wait or make a network request; the client of a session hears nothing of the update. The
   notice stays opt-in for installs that do not update themselves and uses the last request time,
   not the retry flag.
8. **npm.** The entry `ulsp install` writes, and every page, names `@developerz.ai/ulsp@latest`.
   npx may run what a bare name once fetched: measured with an aged cache, npm 8.19.4 and 9.0.0 to
   9.6.0 run that copy, and 8.6, 8.9, 9.6.7, 10.9 and 11.21 ask the registry. In a project whose
   `node_modules` holds an older one, 11.21 runs that. With the tag, 8.6.0, 8.19.4, 9.9.4, 10.9.4
   and 11.21.3 ran the newest. An entry with the bare name counts as outdated, and
   `ulsp install --client <name>` updates it.

**What is sent.** To `api.github.com`, normally once a day:
`GET /repos/developerz-ai/universal-lsp/releases?per_page=20`, with `User-Agent: ulsp/<version>`,
`Accept` and `X-GitHub-Api-Version`. When there is something to install, a `GET` each for its
`SHA256SUMS`, their signature and this platform's archive, with the same `User-Agent`. So GitHub
sees an address, a version, a platform and a time. A local abort due to a confirmed Windows
sharing violation can lead to another request within 24 hours. An ordinary network failure does
not allow an early retry. There is no identifier, no cookie, nothing of the code, and nothing
goes to us.

**The state** is `<state>/ulsp/update.json`, 1.0's file with more keys. 1.0.0 reads past them, and
drops them when it writes the file (its `--notice`); from this version on, a key that is not known
stays.

## Consequences

- A machine that serves ulsp normally asks GitHub once a day, unless told not to. "Serving never
  touches the network" is true of the processes that serve, and no longer of the machine.
- A bad release has a day to be pulled: made a prerelease or deleted, no install takes it
  by itself. After that it reaches everybody within a day or so, and what helps is the next release.
  [releasing.md](../../engine/releasing.md#a-bad-release) says what to do.
- The release key now guards machines that nobody watches. It was the only guard before, too.
- A binary with no commit stamped into it counts as a development build and never updates. The
  release build checks that its binary does not (`scripts/binary-smoke.ts --release`).
- Ordinary failures keep the daily cadence. A confirmed Windows sharing violation can be retried
  on the next eligible session. See `doctor`, `daemon status` and the log for the result.
- [Windows CI job 161883863254](https://github.com/developerz-ai/universal-lsp/actions/runs/52340755105/job/161883863254)
  recorded the 60 s `last_update` assertion failing after a generic cancellation. It did not record
  a native sharing error or identify which check stopped the update. The controlled Windows test
  asserts `ERROR_SHARING_VIOLATION` independently; the earlier failure does not establish sharing.
- A long session keeps the version it started with, and its daemon beside the new one, for as long as
  that daemon lives; then an agent's goes on at the new one.

## Alternatives rejected

- **As it was: a command and an opt-in notice.** The people who most need an update never see
  either.
- **A check from the daemon, or a thread of the shim.** Puts TLS into the serving process, and the
  proof that it is offline would be gone.
- **A timer of the system** (systemd, launchd, Task Scheduler). A second thing to install, remove
  and explain, on three systems, for one request a day that a session can start.
- **Ask first, install on a yes.** An agent is at the other end, and a yes from it is nobody's.
- **Install at once.** Then a bad release is on every machine before anybody has seen it.
- **New major versions too.** They may break what a person built on ulsp
  ([0024](0024-what-one-point-zero-promises.md)): that is a decision.
- **Restart the daemon after an update.** It would cut sessions off for a version they can do without.
- **Update what npm or another manager installed.** Two updaters over one file (0016).
- **An environment variable for the server or the key**, to test it by. It would be a way around the
  signature in every install; the tests build a program of their own.

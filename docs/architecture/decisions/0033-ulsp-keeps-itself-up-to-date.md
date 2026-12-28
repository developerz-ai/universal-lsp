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
3. **How often.** At most one request for the list of releases in 24 hours per user, counted
   with the notice's, and sooner after one that failed
   ([amended](#amendment-2026-12-28-what-failed-is-tried-again-within-the-day)). The time is written
   before the request, so a machine that is offline does not try at every session. One update at a
   time, by a lock the system releases with its holder; a person's `ulsp update` takes the same one.
4. **What.** The newest stable release of the same major version that was published at least 24
   hours ago. Never a prerelease, an older version or a new major version. A new major version
   is only reported.
5. **A person's choice wins.** After `--rollback`, the version rolled back from is skipped until
   there is a newer one. After `--version X.Y.Z` automatic updates stay off until `ulsp update`
   without `--version`, or `--auto on`. Both commands say so. What a person changes while an update
   downloads stops it.
6. **Nothing is restarted.** The next session starts the new binary, and the version handshake
   ([0013](0013-process-modes-daemon-and-runner.md)) drains the old daemon, which serves its own
   sessions to their end. Under a service manager it leaves them to the new one
   ([0015](0015-lazy-workspaces-and-cross-process-sharing.md#amendment-2026-12-25-an-mcp-session-outlives-its-daemon)).
7. **It says what it did.** `ulsp doctor` and `ulsp daemon status`: on or off and why, the last check
   and its result, the last automatic update. One line per check in the daemon's log. The client
   of a session hears nothing of it. The notice stays for installs that do not update
   themselves, and a ulsp that does prints none.
8. **npm.** The entry `ulsp install` writes, and every page, names `@developerz.ai/ulsp@latest`.
   npx may run what a bare name once fetched: measured with an aged cache, npm 8.19.4 and 9.0.0 to
   9.6.0 run that copy, and 8.6, 8.9, 9.6.7, 10.9 and 11.21 ask the registry. In a project whose
   `node_modules` holds an older one, 11.21 runs that. With the tag, 8.6.0, 8.19.4, 9.9.4, 10.9.4
   and 11.21.3 ran the newest. An entry with the bare name counts as outdated, and
   `ulsp install --client <name>` updates it.

**What is sent.** To `api.github.com`, once a day, or after a failure as below:
`GET /repos/developerz-ai/universal-lsp/releases?per_page=20`, with `User-Agent: ulsp/<version>`,
`Accept` and `X-GitHub-Api-Version`. When there is something to install, a `GET` each for its
`SHA256SUMS`, their signature and this platform's archive, with the same `User-Agent`. So GitHub
sees an address, a version, a platform and a time. There is no identifier, no cookie, nothing of
the code, and nothing goes to us.

**The state** is `<state>/ulsp/update.json`, 1.0's file with more keys. 1.0.0 reads past them, and
drops them when it writes the file (its `--notice`); from this version on, a key that is not known
stays.

## Consequences

- A machine that serves ulsp now asks GitHub something every day, unless told not to. "Serving never
  touches the network" is true of the processes that serve, and no longer of the machine.
- A bad release has a day to be pulled: made a prerelease or deleted, no install takes it
  by itself. After that it reaches everybody within a day or so, and what helps is the next release.
  [releasing.md](../../engine/releasing.md#a-bad-release) says what to do.
- The release key now guards machines that nobody watches. It was the only guard before, too.
- A binary with no commit stamped into it counts as a development build and never updates. The
  release build checks that its binary does not (`scripts/binary-smoke.ts --release`).
- An update that fails does so until the cause is gone, soon every day, and says it only in
  `doctor`, `daemon status` and the log.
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

## Amendment (2026-12-28): what failed is tried again within the day

**Context.** Whatever a check came to, the next one was a day later. A network that was away as the
first session of the morning began, or a binary that a virus scanner had open for a second, cost the
day.

**Decision.** The state counts the automatic checks in a row that did not come to their end
(`failures`). The next one is due an hour after the first of them, then 4, 16 and 24 hours after the
one before. One that finds nothing newer, or installs what it found, sets the count back.

- The count is written before the request, as the time is: a check that never comes back is one
  that failed, and no session makes it again within the hour.
- Every failure counts alike. Which of them pass is a guess (a bad checksum may be a proxy's error
  page), and a wrong one costs a user the update or GitHub the downloads.
- 1.5 and older read past the count, and wait their day.

**Consequences.** With sessions all day, an update that always fails is tried ten times in the first
week (after 0, 1, 5, 21, 45, 69, … hours), where it was seven times: ten requests for the list, and
ten downloads of about 16 MB when it is the last step that fails. From the second day on it is once a
day, as before. Without a network nothing is sent, and it costs a session nothing.

**Rejected.**

- **Again at the next session.** A machine that starts fifty a day would fetch fifty times 16 MB for a
  release that does not run on it.
- **A list of the errors that pass.** Three systems, a TLS library and GitHub's answers: it would be
  wrong the first time something new fails.

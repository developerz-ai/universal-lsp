/**
 * Watch-limit exhaustion without touching the machine's limit: a daemon of its own runs
 * in a user namespace whose inotify limit (`/proc/sys/user/max_inotify_watches`, per
 * namespace) is set low, as this user, on a large repository. Everything else on the
 * machine keeps the system limit. Needs passwordless sudo (an unprivileged user namespace
 * is refused on hosts that restrict them), `unshare` and `setpriv`; without them the
 * check is a gap, never a pass. With them, a daemon that does not start fails the check.
 */
import { randomUUID } from 'node:crypto';
import { readdirSync, statSync } from 'node:fs';
import { join, relative } from 'node:path';

import { OWN_GROUP, run, track } from '../../lib/cmd.ts';
import { step } from '../../lib/log.ts';
import { fnv1a } from '../lib/stats.ts';
import { McpClient } from '../mcp/client.ts';
import { resultOf, textOf } from '../mcp/shapes.ts';
import { AGENT, type Asks, settle } from './agents.ts';
import { SoakDaemon } from './daemon.ts';
import { foundMarker, markerFile, type SoakRepo, writeIn } from './repos.ts';
import type { WatchLimitRecord } from './verdicts.ts';

/**
 * Run as root: unshare a user namespace mapping this user to itself (and root to root, so
 * the shell that sets the limit holds the namespace's capabilities), set the namespace's
 * watch limit, then drop to the user for good and exec the daemon.
 */
const USERNS_SH = `#!/usr/bin/env bash
set -euo pipefail
uid=$1 gid=$2 limit=$3; shift 4
dir=$(mktemp -d); go=$dir/go; mkfifo "$go"
unshare --user -- bash -c 'read -r _ < "$1"; rm -f "$1"; exec bash -c '"'"'echo "$1" > /proc/sys/user/max_inotify_watches; shift; exec "$@"'"'"' _ "\${@:2}"' _ "$go" "$limit" \\
  setpriv --reuid="$uid" --regid="$gid" --clear-groups --inh-caps=-all -- "$@" &
child=$!
# Whatever fails below, the child waiting on the fifo, root in its namespace, goes too.
trap 'kill "$child" 2>/dev/null || true; rm -rf "$dir"' EXIT
until [ "$(readlink /proc/$child/ns/user)" != "$(readlink /proc/self/ns/user)" ]; do
  kill -0 "$child"; sleep 0.01
done
printf '0 0 1\\n%s %s 1\\n' "$uid" "$uid" | dd of=/proc/$child/uid_map bs=64 status=none
printf '0 0 1\\n%s %s 1\\n' "$gid" "$gid" | dd of=/proc/$child/gid_map bs=64 status=none
echo go > "$go"
wait $child
`;

const SETTLE_CAP_MS = 600_000;
const SEEN_CAP_MS = 90_000;

/** Pure: the inodes an inotify descriptor watches, from `/proc/<pid>/fdinfo/<fd>` text (hex). */
export function watchedInodes(fdinfo: string): Set<bigint> {
  const out = new Set<bigint>();
  for (const m of fdinfo.matchAll(/^inotify wd:\S+ ino:([0-9a-f]+) /gm))
    out.add(BigInt(`0x${m[1]}`));
  return out;
}

interface Directory {
  path: string;
  ino: bigint;
}

/**
 * Pure: the deepest directory the daemon does not watch, ties picked by hash. Only one
 * confirmed unwatched times the fallback rescan: depth alone may land on a watched one
 * when the limit ran out elsewhere.
 */
export function unwatchedDirectory(dirs: Directory[], watched: Set<bigint>): string | null {
  const depth = (d: string) => d.split('/').length;
  const free = dirs.filter((d) => !watched.has(d.ino)).map((d) => d.path);
  const deepest = Math.max(0, ...free.map(depth));
  return free.filter((d) => depth(d) === deepest).sort((a, b) => fnv1a(a) - fnv1a(b))[0] ?? null;
}

function directories(root: string): Directory[] {
  const out: Directory[] = [];
  const walk = (dir: string) => {
    for (const e of readdirSync(dir, { withFileTypes: true })) {
      if (!e.isDirectory() || e.name === '.git' || e.name === '__soak__') continue;
      const full = join(dir, e.name);
      out.push({ path: relative(root, full), ino: statSync(full, { bigint: true }).ino });
      walk(full);
    }
  };
  walk(root);
  return out;
}

/** What `pid` watches, read as root: the namespace's daemon's /proc entries are root's. */
async function watchedBy(pid: number): Promise<Set<bigint>> {
  const r = await run([
    'sudo',
    '-n',
    'sh',
    '-c',
    'cat /proc/"$1"/fdinfo/* 2>/dev/null; true',
    '_',
    String(pid),
  ]);
  return watchedInodes(r.stdout);
}

async function why(): Promise<string | null> {
  for (const bin of ['unshare', 'setpriv'])
    if ((await run(['sh', '-c', `command -v ${bin}`])).code !== 0) return `no ${bin}`;
  if ((await run(['sudo', '-n', 'true'])).code !== 0)
    return 'needs passwordless sudo to create the user namespace';
  return null;
}

async function call(
  c: Asks,
  name: string,
  args: Record<string, string | number>,
  timeoutMs: number = AGENT.callTimeoutMs,
) {
  const r = await c.request('tools/call', { name, arguments: args }, timeoutMs);
  const result = resultOf(r.msg);
  return result === null ? '' : textOf(result);
}

/**
 * How long until a search answers with `name`; null past the cap or once the session is
 * lost. A search gets no more than what is left of the cap, and a later answer is too late.
 */
export async function seenAfter(
  c: Asks,
  name: string,
  path: string,
  clock = () => performance.now(),
): Promise<number | null> {
  const started = clock();
  for (let left = SEEN_CAP_MS; left > 0 && c.open; left = SEEN_CAP_MS - (clock() - started)) {
    const answer = await call(c, 'search', { query: name }, Math.min(AGENT.callTimeoutMs, left));
    const ms = clock() - started;
    if (foundMarker(answer, name, path)) return ms <= SEEN_CAP_MS ? ms : null;
    await Bun.sleep(500);
  }
  return null;
}

type Edits = Pick<WatchLimitRecord, 'degraded' | 'problem' | 'watchedMs' | 'unwatchedMs'>;

/**
 * An edit where the daemon watches and one where it does not, each timed until a search
 * answers with it; a string: why they could not be. `watched` reads what the daemon watches.
 */
export async function probeEdits(
  c: Asks,
  scratch: string,
  repo: Pick<SoakRepo, 'root' | 'language'>,
  watched: () => Promise<Set<bigint>>,
  clock = () => performance.now(),
): Promise<Edits | string> {
  // Names nothing had before this run: an answer with one can only come from the edit.
  const fresh = randomUUID().replaceAll('-', '');
  const settled = await settle(c, SETTLE_CAP_MS, clock);
  if (settled.ms === null) return `the workspace did not settle before the edits: ${settled.last}`;
  // Its /proc entries are root's (it was started from root's credentials): "degraded" in
  // its own status is the proof the namespace's limit holds, its fdinfo which directories.
  const status = await call(c, 'status', {});
  // Read before the first edit: an edit made first could be indexed while root's scan runs.
  const watches = await watched();
  // The root is the first directory watched; a deep one is past any low limit.
  if (!watches.has(statSync(repo.root, { bigint: true }).ino))
    return `the repository root is not among the ${watches.size} directories the daemon watches`;
  const deep = unwatchedDirectory(directories(repo.root), watches);
  if (deep === null) return `every directory is among the ${watches.size} the daemon watches`;
  const edit = async (dir: string, slot: number, name: string) => {
    const marker = markerFile(repo.language, 9, slot, name);
    const path = join(dir, `${name}.${marker.path.split('.').pop()}`);
    writeIn(scratch, repo.root, path, marker.text);
    return seenAfter(c, name, path, clock);
  };
  return {
    degraded: /^\s*watch: native, degraded$/m.test(status),
    problem: /^\s*watch_problem: (.*)$/m.exec(status)?.[1] ?? '',
    watchedMs: await edit('.', 0, `soak_watch_root_${fresh}`),
    unwatchedMs: await edit(deep, 1, `soak_watch_deep_${fresh}`),
  };
}

/** The phase's daemon directory: made before the main run, so a bad path fails at once, not after an hour. */
export const watchLimitDaemon = (scratch: string) => new SoakDaemon(join(scratch, 'w'));

export async function watchLimitPhase(
  scratch: string,
  daemon: SoakDaemon,
  bin: string,
  repo: SoakRepo,
  limit: number,
): Promise<WatchLimitRecord | string> {
  const missing = await why();
  if (missing) return missing;
  daemon.install(bin);
  const script = join(daemon.dir, 'userns.sh');
  writeIn(scratch, daemon.dir, 'userns.sh', USERNS_SH, 0o755);
  const env = Object.entries(daemon.env).map(([k, v]) => `${k}=${v}`);
  const ids = [String(process.getuid?.() ?? 0), String(process.getgid?.() ?? 0)];
  step(`watch limit ${limit}: a daemon in its own user namespace on ${repo.label}`);
  const sudo = Bun.spawn(
    [
      'sudo',
      '-n',
      'bash',
      script,
      ...ids,
      String(limit),
      '--',
      'env',
      ...env,
      daemon.bin,
      'daemon',
      'run',
    ],
    { cwd: daemon.dir, stdio: ['ignore', 'ignore', 'pipe'], detached: OWN_GROUP },
  );
  const exited = track(sudo, sudo.exited);
  // Read as it comes, so the daemon never blocks on a full pipe; the tail is the diagnostic.
  let diagnostic = '';
  void (async () => {
    const decoder = new TextDecoder();
    for await (const chunk of sudo.stderr)
      diagnostic = (diagnostic + decoder.decode(chunk, { stream: true })).slice(-2000);
  })();
  const failed = (failure: string): WatchLimitRecord => ({
    limit,
    failure,
    degraded: false,
    problem: '',
    watchedMs: null,
    unwatchedMs: null,
    alive: false,
  });
  try {
    let pid: number | null = null;
    for (let i = 0; i < 100 && pid === null; i++) {
      pid = await daemon.pid();
      if (pid === null) await Bun.sleep(100);
    }
    // Everything it needs was there: a daemon that did not start is a failure, not a gap.
    if (pid === null) {
      const how = sudo.exitCode === null ? 'still running' : `exit ${sudo.exitCode}`;
      return failed(
        `the daemon in the user namespace never listened (${how}): ${diagnostic.trim() || 'no stderr'}`,
      );
    }
    // Only now: a session with no daemon listening would start one outside the namespace.
    await using c = new McpClient([daemon.bin, 'serve', '--mcp'], repo.root, daemon.env);
    await c.request('initialize', {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'qa', version: '0' },
    });
    c.notify('notifications/initialized');
    const daemonPid = pid;
    const edits = await probeEdits(c, scratch, repo, () => watchedBy(daemonPid));
    if (!c.open) return failed("the session to the namespace's daemon was lost");
    if (typeof edits === 'string') return failed(edits);
    return { limit, failure: null, ...edits, alive: (await daemon.pid()) === pid };
  } finally {
    await daemon.control('stop');
    await Promise.race([exited, Bun.sleep(30_000)]);
  }
}

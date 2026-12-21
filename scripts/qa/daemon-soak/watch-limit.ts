/**
 * Watch-limit exhaustion without touching the machine's limit: a daemon of its own runs
 * in a user namespace whose inotify limit (`/proc/sys/user/max_inotify_watches`, per
 * namespace) is set low, as this user, on a large repository. Everything else on the
 * machine keeps the system limit. Needs passwordless sudo (an unprivileged user namespace
 * is refused on hosts that restrict them), `unshare` and `setpriv`; without them the
 * check is a gap, never a pass.
 */
import { readdirSync, writeFileSync } from 'node:fs';
import { join, relative } from 'node:path';

import { OWN_GROUP, run, track } from '../../lib/cmd.ts';
import { step } from '../../lib/log.ts';
import { fnv1a } from '../lib/stats.ts';
import { McpClient } from '../mcp/client.ts';
import { resultOf, textOf } from '../mcp/shapes.ts';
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

/** Pure: a directory deep in the tree, picked by hash: with a low limit, almost surely unwatched. */
export function deepDirectory(dirs: string[]): string | null {
  const depth = (d: string) => d.split('/').length;
  const deepest = Math.max(0, ...dirs.map(depth));
  const deep = dirs
    .filter((d) => depth(d) >= Math.max(2, deepest - 1))
    .sort((a, b) => fnv1a(a) - fnv1a(b));
  return deep[0] ?? null;
}

function directories(root: string): string[] {
  const out: string[] = [];
  const walk = (dir: string) => {
    for (const e of readdirSync(dir, { withFileTypes: true })) {
      if (!e.isDirectory() || e.name === '.git' || e.name === '__soak__') continue;
      const full = join(dir, e.name);
      out.push(relative(root, full));
      walk(full);
    }
  };
  walk(root);
  return out;
}

async function why(): Promise<string | null> {
  for (const bin of ['unshare', 'setpriv'])
    if ((await run(['sh', '-c', `command -v ${bin}`])).code !== 0) return `no ${bin}`;
  if ((await run(['sudo', '-n', 'true'])).code !== 0)
    return 'needs passwordless sudo to create the user namespace';
  return null;
}

async function call(c: McpClient, name: string, args: Record<string, string | number>) {
  const r = await c.request('tools/call', { name, arguments: args }, 60_000);
  const result = resultOf(r.msg);
  return result === null ? '' : textOf(result);
}

/** How long until a search answers with `name`; null past the cap. */
async function seenAfter(c: McpClient, name: string, path: string): Promise<number | null> {
  const started = performance.now();
  while (performance.now() - started < SEEN_CAP_MS) {
    if (foundMarker(await call(c, 'search', { query: name }), name, path))
      return performance.now() - started;
    await Bun.sleep(500);
  }
  return null;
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
  writeFileSync(script, USERNS_SH, { mode: 0o755 });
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
    { cwd: daemon.dir, stdio: ['ignore', 'ignore', 'ignore'], detached: OWN_GROUP },
  );
  const exited = track(sudo, sudo.exited);
  let pid: number | null = null;
  for (let i = 0; i < 100 && pid === null; i++) {
    pid = await daemon.pid();
    if (pid === null) await Bun.sleep(100);
  }
  // Its /proc entries are root's (it was started from root's credentials): "degraded" in
  // its own status is the proof the namespace's limit holds.
  if (pid === null) return 'the daemon in the user namespace never listened';
  const c = new McpClient([daemon.bin, 'serve', '--mcp'], repo.root, daemon.env);
  try {
    await c.request('initialize', {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'qa', version: '0' },
    });
    c.notify('notifications/initialized');
    const started = performance.now();
    while (performance.now() - started < SETTLE_CAP_MS) {
      if (/pending 0 files/.test(await call(c, 'settle', { timeout_ms: 8000 }))) break;
    }
    const status = await call(c, 'status', {});
    const problem = /^\s*watch_problem: (.*)$/m.exec(status)?.[1] ?? '';
    // The root is the first directory watched; a deep one is past any low limit.
    const watched = markerFile(repo.language, 9, 0, 'soak_watch_root');
    const atRoot = `soak_watch_root.${watched.path.split('.').pop()}`;
    writeIn(scratch, repo.root, atRoot, watched.text);
    const watchedMs = await seenAfter(c, 'soak_watch_root', atRoot);
    const deep = deepDirectory(directories(repo.root));
    let unwatchedMs: number | null = null;
    if (deep !== null) {
      const unwatched = markerFile(repo.language, 9, 1, 'soak_watch_deep');
      const inDeep = join(deep, `soak_watch_deep.${unwatched.path.split('.').pop()}`);
      writeIn(scratch, repo.root, inDeep, unwatched.text);
      unwatchedMs = await seenAfter(c, 'soak_watch_deep', inDeep);
    }
    return {
      limit,
      degraded: /^\s*watch: native, degraded$/m.test(status),
      problem,
      watchedMs,
      unwatchedMs,
      alive: (await daemon.pid()) === pid,
    };
  } finally {
    await c[Symbol.asyncDispose]();
    await daemon.control('stop');
    await Promise.race([exited, Bun.sleep(30_000)]);
  }
}

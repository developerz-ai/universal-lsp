/**
 * The soak's own daemon: its binary at an install path of its own, its socket in its
 * own runtime directory, its cache in the scratch directory. The user's daemon is never
 * reached: every control call carries this environment, and `kill` refuses a process
 * whose executable is not this run's.
 */
import { chmodSync, copyFileSync, mkdirSync, readlinkSync, renameSync } from 'node:fs';
import { join, resolve, sep } from 'node:path';

import { run } from '../../lib/cmd.ts';
import { QaError } from '../lib/stats.ts';

/** sizeof(sockaddr_un::sun_path) on Linux: a longer socket path cannot be bound. */
const SUN_PATH = 108;

export interface WorkspaceRow {
  root: string;
  state: string;
  /** What the daemon is to the workspace's cache: writer, reader or none. */
  role: string;
  pending: number;
  sessions: number;
  reloads: number;
}

/** Pure: the daemon's pid from `ulsp daemon stats`; null when none answered. */
export const parsePid = (stats: string): number | null => {
  const m = /^pid: (\d+)$/m.exec(stats);
  return m ? Number(m[1]) : null;
};

/** Pure: the version a daemon reports in `ulsp daemon status`. */
export const parseVersion = (status: string): string | null =>
  /^summary: ulsp (\S+) \(daemon/m.exec(status)?.[1] ?? null;

/** Pure: one row per workspace of `ulsp daemon status`. */
export function parseWorkspaces(status: string): WorkspaceRow[] {
  const rows: WorkspaceRow[] = [];
  for (const block of status.split(/^- root: /m).slice(1)) {
    const field = (name: string) => new RegExp(`^  ${name}: (.*)$`, 'm').exec(block)?.[1] ?? '';
    const count = (name: string) => Number(field(name).replaceAll(',', '') || 0);
    rows.push({
      root: block.split('\n', 1)[0]?.trim() ?? '',
      state: field('state'),
      role: field('cache_role'),
      pending: count('files_pending'),
      sessions: count('sessions'),
      reloads: count('reloads'),
    });
  }
  return rows;
}

/**
 * Pure: when a workspace unloads and the daemon exits, in the names a release reads. 0.x took bare
 * milliseconds; what followed takes a unit and refuses to start with an old name set.
 */
const limits = (idleMs: number, release: string): Record<string, string> =>
  /^0\./.test(release)
    ? { ULSP_WORKSPACE_IDLE_MS: String(idleMs), ULSP_DAEMON_IDLE_EXIT_MS: '600000' }
    : { ULSP_WORKSPACE_IDLE: `${idleMs}ms`, ULSP_DAEMON_IDLE_EXIT: '10m' };

export class SoakDaemon {
  readonly dir: string;
  /** Where sessions start `ulsp serve --mcp` from: an install location, replaced on upgrade. */
  readonly bin: string;
  /** Of the installed release: read it when a process starts. */
  env: Record<string, string>;
  private readonly base: Record<string, string>;

  constructor(
    dir: string,
    private readonly idleMs?: number,
  ) {
    this.dir = resolve(dir);
    const runtime = join(this.dir, 'run');
    const socket = join(runtime, 'ulsp', `${process.getuid?.() ?? 0}.sock`);
    if (socket.length >= SUN_PATH)
      throw new QaError(
        `the soak daemon's socket ${socket} is ${socket.length} bytes, over the ${SUN_PATH - 1} a Unix ` +
          'socket path allows (fix: a shorter TMPDIR)',
      );
    for (const d of [join(this.dir, 'bin'), runtime, join(this.dir, 'cache')])
      mkdirSync(d, { recursive: true });
    chmodSync(runtime, 0o700);
    this.bin = join(this.dir, 'bin', 'ulsp');
    this.base = {
      XDG_CACHE_HOME: join(this.dir, 'cache'),
      XDG_RUNTIME_DIR: runtime,
      ULSP_NO_UPDATE_CHECK: '1',
    };
    this.env = this.base;
  }

  /**
   * Puts `from` at the install path the way `ulsp update` does (engine/src/update/
   * replace.cpp): a complete file beside it, then one rename. A daemon running the
   * old file keeps it; the next session starts the new one. `release` is what an older
   * release's `--version` says; without it, `from` is this tree's build.
   */
  install(from: string, release = ''): void {
    const next = join(this.dir, 'bin', '.ulsp.new');
    copyFileSync(from, next);
    chmodSync(next, 0o755);
    renameSync(next, this.bin);
    if (this.idleMs !== undefined) this.env = { ...this.base, ...limits(this.idleMs, release) };
  }

  async control(verb: 'stats' | 'status' | 'stop'): Promise<string> {
    const r = await run([this.bin, 'daemon', verb], this.dir, { ...process.env, ...this.env });
    return r.stdout;
  }

  async pid(): Promise<number | null> {
    return parsePid(await this.control('stats'));
  }

  /** True while `pid` runs a binary this run installed. */
  owns(pid: number): boolean {
    try {
      return readlinkSync(`/proc/${pid}/exe`).startsWith(join(this.dir, 'bin') + sep);
    } catch {
      return false;
    }
  }

  /** Until `pid` no longer runs this run's binary, ms; null past `capMs`. */
  async gone(pid: number, capMs: number): Promise<number | null> {
    const started = performance.now();
    while (this.owns(pid)) {
      if (performance.now() - started > capMs) return null;
      await Bun.sleep(50);
    }
    return performance.now() - started;
  }

  /** SIGKILL, mid-session: the crash a daemon must come back from. */
  kill(pid: number): void {
    if (!this.owns(pid))
      throw new QaError(`refusing to kill pid ${pid}: not a daemon this soak started`);
    process.kill(pid, 'SIGKILL');
  }
}

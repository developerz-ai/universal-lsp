// What keeps one bench run apart from the next, and from everything else on the machine: a fresh
// copy of the project, a home of its own, and a mark on every process it starts.
import { randomUUID } from 'node:crypto';
import { cpSync, mkdirSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

/** A home nobody used before, with the folder for sockets that a login would have made. */
export function freshHome(dir: string): string {
  mkdirSync(join(dir, 'run'), { recursive: true, mode: 0o700 });
  return dir;
}

/** A copy of a checkout, without an index that somebody built in it. */
export function copyProject(from: string, to: string): string {
  cpSync(from, to, {
    recursive: true,
    filter: (src) => !/\/\.(codegraph|ulsp|serena)$/.test(src),
  });
  return to;
}

/** All that a tool gets to see of this machine's environment. CodeGraph's telemetry is off. */
export const envFor = (home: string, mark: string): Record<string, string> => ({
  PATH: process.env['PATH'] ?? '',
  HOME: home,
  XDG_RUNTIME_DIR: join(home, 'run'),
  LANG: 'C.UTF-8',
  BENCH_RUN: mark,
  DO_NOT_TRACK: '1',
  CODEGRAPH_TELEMETRY: '0',
  CODEGRAPH_NO_UPDATE_CHECK: '1',
});

/** The processes of one run, whoever started them. `mark` is that run's alone. */
export const running = (mark: string): number[] =>
  readdirSync('/proc')
    .filter((pid) => {
      try {
        return (
          /^\d+$/.test(pid) &&
          readFileSync(`/proc/${pid}/environ`, 'utf8').split('\0').includes(`BENCH_RUN=${mark}`)
        );
      } catch {
        return false; // gone, or another user's
      }
    })
    .map(Number);

/** Stops what one run left behind, and says how many processes that were. */
export function killAll(mark: string): number {
  const first = running(mark).length;
  for (let pids = running(mark); pids.length > 0; pids = running(mark)) {
    for (const pid of pids)
      try {
        process.kill(pid, 'SIGKILL');
      } catch {} // it went by itself
    Bun.sleepSync(20);
  }
  return first;
}

/** A new run's mark. What carries it is stopped when the scope ends, after a failure too. */
export function startRun(): Disposable & { mark: string } {
  const mark = randomUUID();
  return { mark, [Symbol.dispose]: () => void killAll(mark) };
}

/** The `Pss` of a `/proc/<pid>/smaps_rollup`, in bytes. */
export function pssOf(rollup: string): number {
  const kib = /^Pss:\s+(\d+) kB$/m.exec(rollup)?.[1];
  if (kib === undefined) throw new Error('smaps_rollup without a Pss line');
  return Number(kib) * 1024;
}

/**
 * What one run holds in memory, all its processes together. PSS: a page that several processes
 * share is split between them, so nothing counts twice.
 */
export function memoryOf(mark: string): { bytes: number; processes: number } {
  const each = running(mark).flatMap((pid) => {
    try {
      return [pssOf(readFileSync(`/proc/${pid}/smaps_rollup`, 'utf8'))];
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code) return []; // it ended just now
      throw error;
    }
  });
  return { bytes: each.reduce((sum, bytes) => sum + bytes, 0), processes: each.length };
}

/** Linux tells processor time in hundredths of a second, whatever the kernel counts in. */
const TICK_MS = 10;

/** The processor time in a `/proc/<pid>/stat`, in ms: its own and that of the children it waited for. */
export function cpuOf(stat: string): number {
  // The name is in brackets and may hold any character. Behind it comes the third field; the 14th
  // to the 17th are utime, stime, cutime and cstime.
  const times = stat
    .slice(stat.lastIndexOf(')') + 2)
    .split(' ')
    .slice(11, 15)
    .map(Number);
  if (times.length !== 4 || times.some(Number.isNaN)) throw new Error('stat without its times');
  return times.reduce((sum, ticks) => sum + ticks, 0) * TICK_MS;
}

/** The processor time of one run's processes, those that still run, in ms. */
export const cpuOfRunning = (mark: string): number =>
  running(mark).reduce((sum, pid) => {
    try {
      return sum + cpuOf(readFileSync(`/proc/${pid}/stat`, 'utf8'));
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code) return sum; // it ended just now
      throw error;
    }
  }, 0);

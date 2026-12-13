/**
 * One writer per build tree. Two ninjas in one tree overwrite each other's objects
 * and `.ninja_log`, and the failed link that follows reads like a defect in the
 * change. bin/dev and bin/check take `tmp/locks/<tree>.lock` around every step
 * that writes a tree or runs its tests, and the second one waits, naming the first.
 *
 * It is a flock(2): the kernel drops it when the holder dies, SIGKILL included, so
 * there is never a stale file to delete. A build is handed the descriptor
 * (cmd.ts `fds`): a ninja that outlives a killed bin/dev keeps its tree locked
 * until it is done. Tests are not: a daemon one of them leaks would hold it forever.
 */
import { dlopen, read } from 'bun:ffi';
import { closeSync, ftruncateSync, mkdirSync, openSync, readFileSync, writeSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from './git.ts';
import { warn } from './log.ts';

/** The lock files the process that started this one holds, one a line: bin/check runs `bin/dev deps`. */
export const HELD_ENV = 'ULSP_TREE_LOCKS_HELD';
const POLL_MS = 200;
const REMIND_MS = 60_000;

export class TreeLockError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'TreeLockError';
  }
}

export interface TreeLock {
  /** Hand these to a build step, so the lock lasts as long as the build does. */
  fds: number[];
  [Symbol.dispose](): void;
}

const mac = process.platform === 'darwin';

/** libc's flock and errno; opened by the first lock, as most scripts take none. */
function libc() {
  const errno = { args: [], returns: 'ptr' } as const;
  const flock = { args: ['i32', 'i32'], returns: 'i32' } as const;
  if (mac) {
    const { symbols } = dlopen('libSystem.B.dylib', { flock, __error: errno });
    return { flock: symbols.flock, errno: symbols.__error };
  }
  const { symbols } = dlopen('libc.so.6', { flock, __errno_location: errno });
  return { flock: symbols.flock, errno: symbols.__errno_location };
}
let loaded: ReturnType<typeof libc> | undefined;

/** flock(LOCK_EX | LOCK_NB): true when taken, false when another process holds it. */
function tryLock(fd: number): boolean {
  loaded ??= libc();
  if (loaded.flock(fd, 2 | 4) === 0) return true;
  const at = loaded.errno();
  const errno = at === null ? 0 : read.i32(at, 0);
  if (errno === (mac ? 35 : 11)) return false; // EWOULDBLOCK
  throw new TreeLockError(`flock failed with errno ${errno}: is tmp/ on a network filesystem?`);
}

const held = () => (process.env[HELD_ENV] ?? '').split('\n').filter(Boolean);

const clock = (ms: number) =>
  ms < 60_000 ? `${Math.round(ms / 1000)}s` : `${Math.round(ms / 60_000)} min`;

/** Who holds it, from what the holder wrote in the file. */
function holder(path: string): string {
  const [pid, since, ...what] = readFileSync(path, 'utf8').trim().split(' ');
  if (!pid || !since) return 'another process';
  const age = `for ${clock(Date.now() - Number(since))}`;
  try {
    process.kill(Number(pid), 0);
    return `pid ${pid} (${what.join(' ')}), ${age}`;
  } catch {
    return `the build that pid ${pid} (${what.join(' ')}) left running when it was killed`;
  }
}

/** Wait for `build/<tree>` and hold it. `what` is the command, as its user typed it. */
export async function lockTree(
  tree: string,
  what: string,
  root: string = REPO_ROOT,
): Promise<TreeLock> {
  if (process.platform === 'win32') {
    warn(`build/${tree} is not locked on Windows: run one build in it at a time`);
    return { fds: [], [Symbol.dispose]() {} };
  }
  const dir = join(root, 'tmp', 'locks');
  mkdirSync(dir, { recursive: true });
  const path = join(dir, `${tree}.lock`);
  if (held().includes(path)) return { fds: [], [Symbol.dispose]() {} };
  const fd = openSync(path, 'a+');
  const started = Date.now();
  let told = Number.NEGATIVE_INFINITY;
  while (!tryLock(fd)) {
    if (Date.now() - told >= REMIND_MS) {
      const waited = Number.isFinite(told) ? `, ${clock(Date.now() - started)} so far` : '';
      warn(`build/${tree} is in use by ${holder(path)}. Waiting${waited}; Ctrl-C to stop`);
      told = Date.now();
    }
    await Bun.sleep(POLL_MS);
  }
  ftruncateSync(fd);
  writeSync(fd, `${process.pid} ${Date.now()} ${what}\n`);
  process.env[HELD_ENV] = [...held(), path].join('\n');
  return {
    fds: [fd],
    [Symbol.dispose]() {
      process.env[HELD_ENV] = held()
        .filter((other) => other !== path)
        .join('\n');
      closeSync(fd);
    },
  };
}

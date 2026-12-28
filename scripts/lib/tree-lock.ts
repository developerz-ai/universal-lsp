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
 *
 * Every holder also shares `tmp/locks/checkout`. `bin/dev worktree rm` takes that one
 * alone, so no build starts in a worktree on its way out, not even a first one whose
 * tree does not exist yet.
 */
import { dlopen, read } from 'bun:ffi';
import {
  closeSync,
  constants,
  fstatSync,
  ftruncateSync,
  lstatSync,
  mkdirSync,
  openSync,
  readdirSync,
  readFileSync,
  writeSync,
} from 'node:fs';
import { basename, join } from 'node:path';

import { REPO_ROOT } from './git.ts';
import { warn } from './log.ts';

/** The lock files the process that started this one holds, as a JSON array: bin/check runs `bin/dev deps`. */
export const HELD_ENV = 'ULSP_TREE_LOCKS_HELD';
const POLL_MS = 200;
const REMIND_MS = 60_000;
/** No tree's lock file: those end in `.lock`. */
const CHECKOUT = 'checkout';
/** What a holder writes: `<pid> <since> <command>`. */
const RECORD = /^\d+ \d+ [^\n]*\n?$/;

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

/** flock without waiting: true when taken, false when another process holds it. */
function tryLock(fd: number, shared = false): boolean {
  loaded ??= libc();
  if (loaded.flock(fd, (shared ? 1 : 2) | 4) === 0) return true;
  const at = loaded.errno();
  const errno = at === null ? 0 : read.i32(at, 0);
  if (errno === (mac ? 35 : 11)) return false; // EWOULDBLOCK
  throw new TreeLockError(`flock failed with errno ${errno}: is tmp/ on a network filesystem?`);
}

/** The lock files that this process, or one that started it, holds. */
export const held = (): string[] => JSON.parse(process.env[HELD_ENV] || '[]');
const setHeld = (paths: string[]) => {
  process.env[HELD_ENV] = JSON.stringify(paths);
};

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

/** A lock file nobody but a lock holder wrote: empty, or one record. */
export function isLockFile(path: string): boolean {
  const at = lstatSync(path);
  return (
    at.isFile() && (at.size === 0 || (at.size < 4096 && RECORD.test(readFileSync(path, 'utf8'))))
  );
}

/** Open `tmp/locks/<name>`, never through a link. */
function open(root: string, name: string): { path: string; fd: number } {
  const dir = lockPath(root, '');
  mkdirSync(dir, { recursive: true });
  for (const part of [join(root, 'tmp'), dir])
    if (!lstatSync(part).isDirectory())
      throw new TreeLockError(`${part} is a link. Fix: replace it with a directory`);
  const path = join(dir, name);
  try {
    const flags = constants.O_RDWR | constants.O_CREAT | constants.O_NOFOLLOW;
    return { path, fd: openSync(path, flags, 0o644) };
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ELOOP') throw error;
    throw new TreeLockError(`${path} is a link. Fix: remove it`);
  }
}

/** `instead`: what somebody who does not want to wait can do. */
async function wait(taken: () => boolean, what: () => string, instead = '') {
  const started = Date.now();
  let told = Number.NEGATIVE_INFINITY;
  while (!taken()) {
    if (Date.now() - told >= REMIND_MS) {
      const waited = Number.isFinite(told) ? `, ${clock(Date.now() - started)} so far` : '';
      warn(`${what()}. Waiting${waited}; Ctrl-C to stop${instead}`);
      told = Date.now();
    }
    await Bun.sleep(POLL_MS);
  }
}

/** Nothing to give back: this process has it already, or the system has no such lock. */
export const NOTHING: TreeLock = { fds: [], [Symbol.dispose]() {} };

/** Where the lock `name` of the checkout at `root` lives. */
export const lockPath = (root: string, name: string) => join(root, 'tmp', 'locks', name);

/**
 * Wait for the lock file `name` of `root` and hold it. `busy` words the wait for its holder,
 * `instead` what else there is to do.
 */
export async function hold(
  root: string,
  name: string,
  what: string,
  busy: (holder: string) => string,
  instead?: string,
): Promise<TreeLock> {
  const { path, fd } = open(root, name);
  await wait(
    () => tryLock(fd),
    () => busy(holder(path)),
    instead,
  );
  // Only its holder writes it, so it is read while held.
  if (!isLockFile(path)) throw new TreeLockError(`${path} is no lock file. Fix: move it away`);
  ftruncateSync(fd);
  writeSync(fd, `${process.pid} ${Date.now()} ${what}\n`);
  setHeld([...held(), path]);
  return {
    fds: [fd],
    [Symbol.dispose]() {
      setHeld(held().filter((other) => other !== path));
      closeSync(fd);
    },
  };
}

/**
 * Wait for `build/<tree>` and hold it. `what` is the command without its arguments:
 * others read it, and an argument can be a credential. `busy` words the wait for a
 * lock that guards something other than a build tree.
 */
export async function lockTree(
  tree: string,
  what: string,
  root: string = REPO_ROOT,
  busy: (holder: string) => string = (who) => `build/${tree} is in use by ${who}`,
): Promise<TreeLock> {
  if (process.platform === 'win32') {
    warn(`build/${tree} is not locked on Windows: run one build in it at a time`);
    return NOTHING;
  }
  if (basename(tree) !== tree) throw new TreeLockError(`"${tree}" is not the name of a build tree`);
  if (held().includes(lockPath(root, `${tree}.lock`))) return NOTHING;
  const checkout = open(root, CHECKOUT);
  await wait(
    () => tryLock(checkout.fd, true),
    () => `${root} is being removed by bin/dev worktree rm`,
  );
  if (lstatSync(checkout.path, { throwIfNoEntry: false })?.ino !== fstatSync(checkout.fd).ino)
    throw new TreeLockError(`${root} was removed while this waited for it`);
  const lock = await hold(root, `${tree}.lock`, what, busy);
  return {
    fds: [...lock.fds, checkout.fd],
    [Symbol.dispose]() {
      lock[Symbol.dispose]();
      closeSync(checkout.fd);
    },
  };
}

/**
 * Hold a whole checkout that is about to be removed, or say what is running in it.
 * The lock of every tree is taken too: a checkout of an older commit has no other.
 */
export function lockCheckout(root: string): TreeLock | string {
  if (process.platform === 'win32') {
    warn(`${root} is not locked on Windows: make sure nothing builds in it`);
    return { fds: [], [Symbol.dispose]() {} };
  }
  const locks = [open(root, CHECKOUT)];
  const trees = readdirSync(join(root, 'tmp', 'locks'))
    .filter((name) => name.endsWith('.lock'))
    .sort();
  for (const name of trees) locks.push(open(root, name));
  const fds = locks.map(({ fd }) => fd);
  const release = () => fds.forEach(closeSync);
  // The trees first: their files name who is in there.
  const busy = [...locks.slice(1), ...locks.slice(0, 1)].find(({ fd }) => !tryLock(fd));
  if (busy === undefined) return { fds, [Symbol.dispose]: release };
  const who =
    busy === locks[0]
      ? 'a build is starting in it'
      : `build/${basename(busy.path, '.lock')} is in use by ${holder(busy.path)}`;
  release();
  return who;
}

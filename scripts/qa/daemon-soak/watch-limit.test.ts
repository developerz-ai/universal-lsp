import { describe, expect, it } from 'bun:test';

import { existsSync, mkdirSync, statSync } from 'node:fs';
import { join } from 'node:path';

import { Scratch } from '../lib/paths.ts';
import { type FakeCall, fakeSession } from './fake-session.ts';
import { probeEdits, seenAfter, unwatchedDirectory, watchedInodes } from './watch-limit.ts';

// /proc/<pid>/fdinfo/<fd> of an inotify descriptor: one line per watch, the inode in hex.
const FDINFO = [
  'pos:\t0',
  'flags:\t02004000',
  'mnt_id:\t15',
  'ino:\t1057',
  'inotify wd:2 ino:1a2b sdev:800001 mask:fce ignored_mask:0 fhandle-bytes:8 fhandle-type:1 f_handle:2b1a0000',
  'inotify wd:1 ino:10 sdev:800001 mask:fce ignored_mask:0 fhandle-bytes:8 fhandle-type:1 f_handle:10000000',
  '',
].join('\n');

describe('the watch-limit probe', () => {
  it("reads the watched inodes from the daemon's inotify descriptors, not the descriptor's own", () => {
    expect(watchedInodes(FDINFO)).toEqual(new Set([0x1a2bn, 0x10n]));
    expect(watchedInodes('pos:\t0\nino:\t99\n')).toEqual(new Set());
  });

  it('edits only a directory confirmed unwatched, the deepest it can', () => {
    const dirs = [
      { path: 'a', ino: 1n },
      { path: 'a/b', ino: 2n },
      { path: 'a/b/c', ino: 3n },
      { path: 'a/b/d', ino: 4n },
      { path: 'e/f', ino: 5n },
    ];
    // The deep directories a hash alone could pick are watched: the probe moves on.
    expect(unwatchedDirectory(dirs, new Set([1n, 3n, 4n, 5n]))).toBe('a/b');
    expect(unwatchedDirectory(dirs, new Set([1n, 2n, 3n]))).toBe('a/b/d');
    expect(unwatchedDirectory(dirs, new Set([1n, 2n, 3n, 4n, 5n]))).toBeNull();
  });
});

describe('timing an edit', () => {
  const found = '#1 function soak_x a.ts:1  export function soak_x';

  it('gives no search more than what is left of the 90 s, and rejects a later answer', async () => {
    let now = 0;
    const timeouts: number[] = [];
    const after = (ms: number) =>
      fakeSession(({ timeoutMs }) => {
        timeouts.push(timeoutMs);
        now += ms;
        return found;
      });
    expect(await seenAfter(after(90_000), 'soak_x', 'a.ts', () => now)).toBe(90_000);
    expect(await seenAfter(after(90_001), 'soak_x', 'a.ts', () => now)).toBeNull();
    expect(timeouts).toEqual([60_000, 60_000]);
    // 80 s went by without an answer: the next search has the 10 s that are left.
    timeouts.length = 0;
    const late = fakeSession(({ timeoutMs }) => {
      timeouts.push(timeoutMs);
      now += 80_000;
      return timeouts.length === 1 ? null : found;
    });
    expect(await seenAfter(late, 'soak_x', 'a.ts', () => now)).toBeNull();
    expect(timeouts).toEqual([60_000, 10_000]);
  });
});

// writeIn, which writes them, needs Linux's /proc.
describe.skipIf(process.platform !== 'linux')('the edits of the probe', () => {
  const repoIn = (scratch: Scratch) => {
    const root = join(scratch.dir, 'repos', 'r0');
    mkdirSync(join(root, 'lib', 'deep'), { recursive: true });
    return { root, language: 'typescript' };
  };
  const inode = (path: string) => statSync(path, { bigint: true }).ino;
  const STATUS = '  watch: native, degraded\n  watch_problem: limit reached in lib\n';

  it('are never written while the first index is still running', async () => {
    using scratch = new Scratch('soak-probe-unsettled');
    const repo = repoIn(scratch);
    let now = 0;
    const c = fakeSession(() => {
      now += 60_000;
      return 'index: epoch 1, pending 9 files';
    });
    const scan = async () => new Set([inode(repo.root)]);
    const r = await probeEdits(c, scratch.dir, repo, scan, () => now);
    expect(r).toBe(
      'the workspace did not settle before the edits: index: epoch 1, pending 9 files',
    );
    expect(existsSync(join(repo.root, 'soak_watch_root.ts'))).toBe(false);
  });

  it('start once the root watch is confirmed: the scan is not in the measured time', async () => {
    using scratch = new Scratch('soak-probe-order');
    const repo = repoIn(scratch);
    const atRoot = 'soak_watch_root.ts';
    const inDeep = 'lib/deep/soak_watch_deep.ts';
    let now = 0;
    const answer = ({ tool, args }: FakeCall) => {
      if (tool === 'settle') return 'index: epoch 1, pending 0 files';
      if (tool === 'status') return STATUS;
      now += 40;
      return `#1 function ${args.query} ${args.query === 'soak_watch_root' ? atRoot : inDeep}:1`;
    };
    const scan = async () => {
      expect(existsSync(join(repo.root, atRoot))).toBe(false);
      now += 5_000;
      return new Set([inode(repo.root), inode(join(repo.root, 'lib'))]);
    };
    expect(await probeEdits(fakeSession(answer), scratch.dir, repo, scan, () => now)).toEqual({
      degraded: true,
      problem: 'limit reached in lib',
      watchedMs: 40,
      unwatchedMs: 40,
    });
    expect(existsSync(join(repo.root, inDeep))).toBe(true);
  });
});

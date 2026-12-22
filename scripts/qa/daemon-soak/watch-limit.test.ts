import { describe, expect, it } from 'bun:test';

import { unwatchedDirectory, watchedInodes } from './watch-limit.ts';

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

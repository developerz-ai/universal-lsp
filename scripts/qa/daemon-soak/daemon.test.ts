import { describe, expect, it } from 'bun:test';
import { join } from 'node:path';

import { scratchDir } from '../../lib/scratch.ts';
import { parsePid, parseVersion, parseWorkspaces, SoakDaemon } from './daemon.ts';

const STATUS = `status: ok
summary: ulsp 0.7.0 (daemon, pid 1073035), up 0s, 2 workspace(s), 1 session(s)
version: 0.7.0
workspaces: 2
- root: /tmp/s/repos/r0
  state: warm
  cache_role: writer
  files_pending: 0
  sessions: 1
  reloads: 0
  watch: native, ok
- root: /tmp/s/repos/r1
  state: evicted
  cache_role: none
  files_pending: 12
  sessions: 1
  reloads: 3
`;

describe("the soak daemon's control answers", () => {
  it('give the pid, the version and each workspace with its state', () => {
    expect(parsePid('status: ok\npid: 42\nthreads: 1\n')).toBe(42);
    expect(parsePid('daemon: not running (/x.sock)\n')).toBeNull();
    expect(parseVersion(STATUS)).toBe('0.7.0');
    expect(parseVersion('daemon: not running\n')).toBeNull();
    expect(parseWorkspaces(STATUS)).toEqual([
      {
        root: '/tmp/s/repos/r0',
        state: 'warm',
        role: 'writer',
        pending: 0,
        sessions: 1,
        reloads: 0,
      },
      {
        root: '/tmp/s/repos/r1',
        state: 'evicted',
        role: 'none',
        pending: 12,
        sessions: 1,
        reloads: 3,
      },
    ]);
    expect(parseWorkspaces('status: ok\nworkspaces: 0\n')).toEqual([]);
  });
});

describe('the soak daemon', () => {
  it('refuses a directory whose socket path could not be bound', () => {
    using scratch = scratchDir('ulsp-qa-sock-');
    expect(() => new SoakDaemon(join(scratch.dir, 'x'.repeat(100)))).toThrow(
      'fix: a shorter TMPDIR',
    );
  });

  it('never kills a process it did not start', () => {
    using scratch = scratchDir('ulsp-qa-owns-');
    const d = new SoakDaemon(join(scratch.dir, 'd'));
    expect(d.owns(process.pid)).toBe(false);
    expect(() => d.kill(process.pid)).toThrow('not a daemon this soak started');
  });
});

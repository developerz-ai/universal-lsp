import { describe, expect, it } from 'bun:test';
import { writeFileSync } from 'node:fs';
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
  files_pending: 1,204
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
        pending: 1_204,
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

  it('sets its limits in the names the installed release reads, and only those', () => {
    using scratch = scratchDir('ulsp-qa-limits-');
    const bin = join(scratch.dir, 'ulsp');
    writeFileSync(bin, '');
    const d = new SoakDaemon(join(scratch.dir, 'd'), 240_000);
    const limits = () => Object.entries(d.env).filter(([name]) => /IDLE/.test(name));
    d.install(bin, '0.7.0');
    expect(limits()).toEqual([
      ['ULSP_WORKSPACE_IDLE_MS', '240000'],
      ['ULSP_DAEMON_IDLE_EXIT_MS', '600000'],
    ]);
    // 1.0 refuses to start with a name of 0.x set: an upgrade leaves none behind.
    for (const release of [undefined, '1.0.0']) {
      d.install(bin, release);
      expect(limits()).toEqual([
        ['ULSP_WORKSPACE_IDLE', '240000ms'],
        ['ULSP_DAEMON_IDLE_EXIT', '10m'],
      ]);
    }
    const plain = new SoakDaemon(join(scratch.dir, 'p'));
    plain.install(bin);
    expect(Object.keys(plain.env).filter((name) => /IDLE/.test(name))).toEqual([]);
  });
});

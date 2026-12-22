import { describe, expect, it } from 'bun:test';

import { chmodSync, existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { Scratch } from '../lib/paths.ts';
import { McpClient } from '../mcp/client.ts';
import type { RunState, Session } from './agents.ts';
import { fakeSession } from './fake-session.ts';
import type { SoakRepo } from './repos.ts';
import { linger, oldExitBudget, overlap, UPGRADE } from './upgrade.ts';

describe('the upgrade overlap', () => {
  it('fails at once when the lingering old session is lost, whatever other sessions answer', async () => {
    // Reads the first search, then exits: the lingering session is gone before any warm-up.
    await using client = new McpClient(['sh', '-c', 'read -r _'], '/', {});
    const refuse = () => {
      throw new Error('the daemon must not be asked: the overlap already failed');
    };
    const s = {
      started: performance.now(),
      upgradeAt: 0,
      stop: new AbortController(),
      daemon: { control: refuse },
    } as unknown as RunState;
    const repo = { root: '/', names: ['main'] } as unknown as SoakRepo;
    const started = performance.now();
    const r = await overlap(s, '0.7.0', { session: { client, since: 0, binary: 'old' }, repo });
    expect(r).toBeNull();
    expect(performance.now() - started).toBeLessThan(2_000);
  });

  const status = (version: string, role: string) =>
    `status: ok\nsummary: ulsp ${version} (daemon, pid 7), up 9s, 1 workspace(s), 1 session(s)\n` +
    `- root: /r\n  state: warm\n  cache_role: ${role}\n  files_pending: 0\n`;

  /** The new daemon's role beside the old session's own report of its daemon's. */
  async function measured(newRole: string, oldRole: string): Promise<number | null> {
    const client = fakeSession(({ tool }) =>
      tool === 'status' ? status('0.5.0', oldRole) : 'summary: 1 matches',
    );
    const s = {
      started: performance.now(),
      upgradeAt: 0,
      stop: new AbortController(),
      daemon: { control: async () => status('0.7.0', newRole) },
    } as unknown as RunState;
    const session = { client, since: 0, binary: 'old' } as unknown as Session;
    const repo = { root: '/r', names: ['main'] } as unknown as SoakRepo;
    return overlap(s, '0.7.0', { session, repo });
  }

  it('is none when either side answers after the cap', async () => {
    for (const late of ['the new one', 'the old one']) {
      let now = 0;
      const pass = (who: string) => {
        now += who === late ? UPGRADE.overlapCapMs : 1;
      };
      const client = fakeSession(({ tool }) => {
        if (tool !== 'status') return 'summary: 1 matches';
        pass('the old one');
        return status('0.5.0', 'writer');
      });
      const control = async () => {
        pass('the new one');
        return status('0.7.0', 'reader');
      };
      const s = {
        started: 0,
        upgradeAt: 0,
        stop: new AbortController(),
        daemon: { control },
      } as unknown as RunState;
      const session = { client, since: 0, binary: 'old' } as unknown as Session;
      const repo = { root: '/r', names: ['main'] } as unknown as SoakRepo;
      expect(await overlap(s, '0.7.0', { session, repo }, () => now)).toBeNull();
    }
  });

  it('counts only while the old daemon writes the workspace and the new one reads it', async () => {
    expect(await measured('reader', 'writer')).toBeGreaterThanOrEqual(0);
    // Both sessions answer, but the old daemon holds the writer lock no more.
    expect(await measured('writer', 'reader')).toBeNull();
    expect(await measured('writer', 'writer')).toBeNull();
    expect(await measured('reader', 'none')).toBeNull();
  });
});

describe('the lingering session', () => {
  it('is ended when its first search fails, not left behind the error', async () => {
    using scratch = new Scratch('soak-linger');
    const bin = join(scratch.dir, 'ulsp');
    const pidFile = join(scratch.dir, 'pid');
    // Answers initialize, then the search with an error, and stays open.
    writeFileSync(
      bin,
      `#!/bin/sh
echo $$ > '${pidFile}'
read -r _; echo '{"jsonrpc":"2.0","id":1,"result":{}}'
read -r _; read -r _; echo '{"jsonrpc":"2.0","id":2,"error":{"code":1,"message":"no"}}'
read -r _
`,
    );
    chmodSync(bin, 0o755);
    const s = {
      started: performance.now(),
      upgradeAt: null,
      stop: new AbortController(),
      binary: 'old',
      oldSessions: 0,
      daemon: { bin, env: {} },
    } as unknown as RunState;
    const repo = { index: 0, files: 1, label: 'go-small', root: scratch.dir, names: ['main'] };
    await expect(linger(s, [repo as unknown as SoakRepo])).rejects.toThrow('did not answer');
    expect(existsSync(pidFile)).toBe(true);
    const pid = Number(readFileSync(pidFile, 'utf8'));
    expect(() => process.kill(pid, 0)).toThrow('ESRCH');
  });
});

describe("the old daemon's exit", () => {
  it('is timed from the last old session closing, not from when the driver starts waiting', () => {
    expect(oldExitBudget(10_000, 10_000)).toBe(UPGRADE.oldExitCapMs);
    expect(oldExitBudget(10_000, 30_000)).toBe(UPGRADE.oldExitCapMs - 20_000);
    expect(oldExitBudget(10_000, 10_000 + UPGRADE.oldExitCapMs + 5_000)).toBe(0);
  });
});

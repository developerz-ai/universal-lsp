import { describe, expect, it } from 'bun:test';

import { McpClient } from '../mcp/client.ts';
import type { RunState } from './agents.ts';
import type { SoakRepo } from './repos.ts';
import { oldExitBudget, overlap, UPGRADE } from './upgrade.ts';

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
      daemon: { control: refuse },
    } as unknown as RunState;
    const repo = { root: '/', names: ['main'] } as unknown as SoakRepo;
    const started = performance.now();
    const r = await overlap(s, '0.7.0', { session: { client, since: 0, binary: 'old' }, repo });
    expect(r).toBeNull();
    expect(performance.now() - started).toBeLessThan(2_000);
  });
});

describe("the old daemon's exit", () => {
  it('is timed from the last old session closing, not from when the driver starts waiting', () => {
    expect(oldExitBudget(10_000, 10_000)).toBe(UPGRADE.oldExitCapMs);
    expect(oldExitBudget(10_000, 30_000)).toBe(UPGRADE.oldExitCapMs - 20_000);
    expect(oldExitBudget(10_000, 10_000 + UPGRADE.oldExitCapMs + 5_000)).toBe(0);
  });
});

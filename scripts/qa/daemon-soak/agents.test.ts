import { describe, expect, it } from 'bun:test';

import { chmodSync, mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { Scratch } from '../lib/paths.ts';
import { McpClient } from '../mcp/client.ts';
import { AGENT, agent, type RunState, settle } from './agents.ts';
import { fakeSession } from './fake-session.ts';
import type { SoakRepo } from './repos.ts';

describe('settling a workspace', () => {
  it('ends at once, reported lost, when the session closes', async () => {
    // Reads the initialize request, then exits: every later call finds the session closed.
    await using c = new McpClient(['sh', '-c', 'read -r _'], '/', {});
    const started = performance.now();
    const r = await settle(c, 300_000);
    expect(r).toEqual({ ms: null, last: 'session lost' });
    expect(performance.now() - started).toBeLessThan(2_000);
  });

  it('gives no request more than what is left of the cap', async () => {
    let now = 0;
    const asked: Array<{ client: number; server: unknown }> = [];
    const c = fakeSession(({ args, timeoutMs }) => {
      asked.push({ client: timeoutMs, server: args.timeout_ms });
      now += 90_000;
      return 'index: epoch 1, pending 9 files';
    });
    expect(await settle(c, 100_000, () => now)).toEqual({
      ms: null,
      last: 'index: epoch 1, pending 9 files',
    });
    expect(asked).toEqual([
      { client: AGENT.callTimeoutMs, server: 8000 },
      { client: 10_000, server: 8000 },
    ]);
    const short: unknown[] = [];
    const last = fakeSession(({ args, timeoutMs }) => {
      short.push(timeoutMs, args.timeout_ms);
      now += 3_000;
      return 'index: epoch 1, pending 0 files';
    });
    expect((await settle(last, 3_000, () => now)).ms).toBe(3_000);
    expect(short).toEqual([3_000, 3_000]);
  });

  it('counts an answer that came after the cap as never settled', async () => {
    let now = 0;
    const c = fakeSession(() => {
      now += 301_000;
      return 'index: epoch 1, pending 0 files';
    });
    expect((await settle(c, 300_000, () => now)).ms).toBeNull();
  });
});

// writeIn, which an agent writes its definitions with, needs Linux's /proc.
describe.skipIf(process.platform !== 'linux')('an agent at the end of the run', () => {
  it('leaves a call incomplete that it may only ask again after the end', async () => {
    using scratch = new Scratch('soak-end');
    const bin = join(scratch.dir, 'ulsp');
    const partial = 'status: partial\\nretry_after: 3600s';
    writeFileSync(
      bin,
      `#!/bin/sh
read -r _; echo '{"jsonrpc":"2.0","id":1,"result":{}}'
read -r _; read -r _
printf '%s\\n' '{"jsonrpc":"2.0","id":2,"result":{"content":[{"type":"text","text":"${partial}"}]}}'
read -r _
`,
    );
    chmodSync(bin, 0o755);
    const root = join(scratch.dir, 'r0');
    mkdirSync(root);
    const m = { askedAfterKill: [], retried: [], samples: [], errors: [], incomplete: [] };
    const started = performance.now();
    const s = {
      scratch: scratch.dir,
      daemon: { bin, env: {} },
      m,
      started,
      deadline: started + 1_800_000,
      kills: [],
      upgradeAt: null,
      binary: 'new',
      switchedAt: new Map(),
    } as unknown as RunState;
    const repo = { index: 0, label: 'go-small', language: 'go', root, names: ['main'] };
    await agent(s, repo as unknown as SoakRepo, 0);
    expect(m).toMatchObject({ retried: [], samples: [], errors: [] });
    expect(s.m.incomplete).toEqual([
      {
        repo: 'go-small',
        why: 'partial',
        askedS: expect.any(Number),
        detail: expect.stringMatching(/^search soak_r0a0t0w\d$/),
      },
    ]);
  });
});

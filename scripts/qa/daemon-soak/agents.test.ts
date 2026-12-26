import { describe, expect, it } from 'bun:test';

import { chmodSync, mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { Scratch } from '../lib/paths.ts';
import { McpClient } from '../mcp/client.ts';
import { AGENT, agent, connect, type RunState, settle } from './agents.ts';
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

  it('is given up at once when the run is stopped, the call in flight included', async () => {
    const stop = new AbortController();
    using scratch = new Scratch('soak-stop');
    const bin = join(scratch.dir, 'ulsp');
    writeFileSync(bin, '#!/bin/sh\nread -r _; read -r _\n');
    chmodSync(bin, 0o755);
    const s = { stop, daemon: { bin, env: {} } } as unknown as RunState;
    await using c = connect(s, '/'); // answers nothing
    const started = performance.now();
    setTimeout(() => stop.abort(), 100);
    expect(await settle(c, 300_000, undefined, stop.signal)).toEqual({
      ms: null,
      last: 'no answer',
    });
    expect(performance.now() - started).toBeLessThan(5_000);
  });
});

describe.skipIf(process.platform !== 'linux')('an agent whose daemon is killed', () => {
  /**
   * What a run of `ms` measured with a daemon killed 100 ms after its start. Each session does
   * `search` in bash for a question, whose id is $id: the first takes it 300 ms.
   */
  async function killed(search: string, ms: number) {
    using scratch = new Scratch('soak-kill');
    const bin = join(scratch.dir, 'ulsp');
    writeFileSync(
      bin,
      `#!/bin/bash
read -r _; echo '{"jsonrpc":"2.0","id":1,"result":{}}'
read -r _; id=2; wait=0.3
while read -r _; do sleep $wait; wait=0; ${search}; id=$((id + 1)); done
`,
    );
    chmodSync(bin, 0o755);
    const root = join(scratch.dir, 'r0');
    mkdirSync(root);
    const started = performance.now();
    const s = {
      scratch: scratch.dir,
      daemon: { bin, env: {} },
      m: {
        askedAfterKill: [],
        retried: [],
        samples: [],
        stale: [],
        errors: [],
        incomplete: [],
        losses: [],
      },
      started,
      deadline: started + ms,
      stop: new AbortController(),
      kills: [],
      upgradeAt: null,
      binary: 'new',
      switchedAt: new Map(),
    } as unknown as RunState;
    setTimeout(() => s.kills.push(performance.now() - started), 100);
    const repo = { index: 0, label: 'go-small', language: 'go', root, names: ['main'] };
    await agent(s, repo as unknown as SoakRepo, 0);
    return s.m;
  }

  it('may not lose its session over it', async () => {
    const m = await killed('exit 0', 600);
    expect(m.losses).toEqual([expect.stringMatching(/^go-small: session ended at \d+ s$/)]);
  });

  it('measures what it had asked, and the first question after it', async () => {
    const answer = `'{"jsonrpc":"2.0","id":%d,"result":{"content":[{"type":"text","text":"status: ok"}]}}\\n'`;
    const m = await killed(`printf ${answer} $id`, 3_000);
    expect(m.losses).toEqual([]);
    expect(m.samples.length).toBeGreaterThan(2);
    // The first was out when the daemon went: it may have been answered just before.
    expect(m.samples.slice(0, 2).map((x) => x.kind)).toEqual(['after-kill', 'after-kill']);
    expect(m.samples[0]?.ms).toBeGreaterThan(250);
    expect(new Set(m.samples.slice(2).map((x) => x.kind))).toEqual(new Set(['steady']));
  });
});

// writeIn, which an agent writes its definitions with, needs Linux's /proc.
describe.skipIf(process.platform !== 'linux')('an agent at the end of the run', () => {
  /**
   * An agent whose first search is answered with `text` after `delayS`, or when it hangs up.
   * The run lasts `ms`, unless `stopAfterMs` ends it while the search is out.
   */
  async function ended(text: string, delayS: number, ms: number, stopAfterMs?: number) {
    using scratch = new Scratch('soak-end');
    const bin = join(scratch.dir, 'ulsp');
    writeFileSync(
      bin,
      `#!/bin/bash
read -r _; echo '{"jsonrpc":"2.0","id":1,"result":{}}'
read -r _; read -r _
read -t ${delayS} -r _
printf '%s\\n' '{"jsonrpc":"2.0","id":2,"result":{"content":[{"type":"text","text":"${text}"}]}}'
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
      deadline: started + ms,
      stop: new AbortController(),
      kills: [],
      upgradeAt: null,
      binary: 'new',
      switchedAt: new Map(),
    } as unknown as RunState;
    const repo = { index: 0, label: 'go-small', language: 'go', root, names: ['main'] };
    if (stopAfterMs !== undefined)
      setTimeout(() => {
        s.deadline = performance.now();
      }, stopAfterMs);
    await agent(s, repo as unknown as SoakRepo, 0);
    expect(m).toMatchObject({ retried: [], samples: [], errors: [] });
    return { incomplete: s.m.incomplete, took: performance.now() - started };
  }
  const call = (why: string) => ({
    repo: 'go-small',
    why,
    askedS: expect.any(Number),
    detail: expect.stringMatching(/^search soak_r0a0t0w\d$/),
  });

  it('leaves a call incomplete that it may only ask again after the end', async () => {
    const { incomplete } = await ended('status: partial\\nretry_after: 3600s', 0, 1_800_000);
    expect(incomplete).toEqual([call('partial')]);
  });

  it('takes no sample from a good answer that comes after the end', async () => {
    // The call was sent with half an hour left: it is waited for, and it is answered.
    const { incomplete } = await ended('status: ok', 1, 1_800_000, 300);
    expect(incomplete).toEqual([call('unanswered')]);
  });

  it('waits no longer than the end', async () => {
    // Many ends: the timer of a call fires on either side of the clock's.
    const runs = Array.from({ length: 12 }, (_, i) => ended('status: ok', 30, 700.1 + i / 12));
    for (const { incomplete, took } of await Promise.all(runs)) {
      expect(incomplete).toEqual([call('unanswered')]);
      expect(took).toBeLessThan(20_000);
    }
  }, 40_000);
});

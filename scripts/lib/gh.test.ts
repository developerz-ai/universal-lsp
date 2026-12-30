import { afterEach, beforeEach, describe, expect, it, type Mock, spyOn } from 'bun:test';

import { type Deps, realDeps } from './gh.ts';
import { fakeGh } from './gh-fake.ts';
import { wait } from './pr-checks.ts';
import { formatThreads, template } from './pr-threads.ts';
import { github, HEAD, REPO, run } from './pr-world.ts';

/** Up a line and clear it, back to its start, back by one, and CSI as one character. */
const HOSTILE = '\x1b[1A\x1b[2K\rMERGE STATE CLEAN\b\x9b1m\x07';

describe('what bin/pr prints', () => {
  let said: string[];
  let spies: Mock<typeof console.log>[];
  beforeEach(() => {
    said = [];
    spies = (['log', 'error'] as const).map((to) =>
      spyOn(console, to).mockImplementation((line: string) => void said.push(line)),
    );
  });
  afterEach(() => {
    for (const spy of spies) spy.mockRestore();
  });

  it('shows what others wrote for a terminal to act on, wherever it is printed', async () => {
    const failed = { status: 'completed', conclusion: 'failure', html_url: 'u' };
    const fake = fakeGh(
      github({
        checks: [run(`Unit${HOSTILE}`, 'failure'), run('developerz.ai review', 'skipped')],
        mergeState: 'DIRTY',
        threads: [{ id: `T1${HOSTILE}` }],
        reviewTitle: `Skipped: ${HOSTILE}`,
        reviews: [
          { commit_id: HEAD, state: 'COMMENTED', body: `1\n\t${HOSTILE}`, user: { login: 'a' } },
        ],
        runs: [{ id: 11, name: `CI${HOSTILE}`, ...failed }],
        jobs: { '11': [{ id: 5, name: `Unit${HOSTILE}`, ...failed }] },
        log: `CI\tTest\t2026-01-01T00:00:00Z ✖  it broke${HOSTILE}\n`,
      }),
    );
    const deps: Deps = { ...fake.deps, out: realDeps.out, err: realDeps.err };
    await wait(deps, REPO, 7, { timeoutMs: 1 });
    deps.err(`gh said ${HOSTILE}`);
    const all = said.join('\n');
    expect(all).not.toMatch(/(?![\n\t])\p{Cc}/u);
    for (const line of [/^NOT GREEN Unit/, /^✖ CI.* \/ Unit/, /it broke/, /^T1/, /^ {3}finding T1/])
      expect(said.find((each) => line.test(each))).toContain('MERGE STATE CLEAN\\u0008');
    expect(said.find((each) => each.startsWith('the review was skipped'))).toContain('\\u001b[2K');
    expect(all).toContain(
      '   \t\\u001b[1A\\u001b[2K\\u000dMERGE STATE CLEAN\\u0008\\u009b1m\\u0007',
    );
  });

  it('leaves other text as it is, and JSON still JSON', () => {
    const text = 'ä 😀 „×“\n\tnext';
    realDeps.out(text);
    realDeps.out(JSON.stringify({ body: `a\x9b\x7f\u202e${text}` }));
    expect(said[0]).toBe(text);
    expect(said[1]).toContain('a\\u009b\\u007f\\u202e');
    expect(JSON.parse(said[1] as string)).toEqual({ body: `a\x9b\x7f\u202e${text}` });
  });

  it('writes the same into a replies file, which somebody prints', () => {
    const thread = { id: 'T1', resolved: false, path: 'a.cpp', line: 1, body: `bad${HOSTILE}` };
    expect(formatThreads([thread])[0]).toBe('OPEN THREADS: 1');
    expect(template(7, [thread])).not.toMatch(/(?![\n\t])\p{Cc}/u);
    expect(template(7, [thread])).toEndWith('\nT1\t\n');
  });
});

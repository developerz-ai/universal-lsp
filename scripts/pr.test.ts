import { describe, expect, it } from 'bun:test';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import type { Repo } from './lib/gh.ts';
import { type Answer, failure, fakeGh, graphqlWith } from './lib/gh-fake.ts';
import { EXIT, merge, POLL_MS, wait } from './lib/pr-checks.ts';
import { ciReport } from './lib/pr-ci.ts';
import { main } from './pr.ts';

const REPO: Repo = { owner: 'acme', name: 'widget', slug: 'acme/widget' };
const HEAD = 'a'.repeat(40);
const OTHER = 'b'.repeat(40);

const run = (name: string, conclusion: string | null = 'success', status = 'completed') => ({
  __typename: 'CheckRun',
  name,
  status: status.toUpperCase(),
  conclusion: conclusion?.toUpperCase() ?? null,
});
const GREEN = [run('Build'), run('developerz.ai review'), run('Aggregate CI')];

interface World {
  head?: string;
  mergeState?: string;
  checks?: unknown[];
  threads?: Array<{ id: string; resolved?: boolean }>;
  runs?: unknown[];
  jobs?: Record<string, unknown[]>;
  log?: string;
}

/** gh as GitHub would answer it, for a PR whose state `world` (or a function per poll) holds. */
function github(world: World | (() => World)) {
  return (args: string[]): Answer => {
    const w = typeof world === 'function' ? world() : world;
    const joined = args.join(' ');
    if (joined.startsWith('repo view')) return 'acme/widget\n';
    if (joined.startsWith('pr view') && joined.includes('statusCheckRollup'))
      return {
        state: 'OPEN',
        headRefOid: w.head ?? HEAD,
        mergeStateStatus: w.mergeState ?? 'CLEAN',
        statusCheckRollup: w.checks ?? GREEN,
      };
    if (joined.startsWith('pr view')) return { headRefOid: w.head ?? HEAD };
    if (graphqlWith(args, 'reviewThreads'))
      return {
        data: {
          repository: {
            pullRequest: {
              reviewThreads: {
                pageInfo: { hasNextPage: false, endCursor: null },
                nodes: (w.threads ?? []).map(({ id, resolved = false }) => ({
                  id,
                  isResolved: resolved,
                  path: 'a.cpp',
                  line: 1,
                  originalLine: 1,
                  opening: { nodes: [{ body: `finding ${id}` }] },
                  latest: { nodes: [{ body: `finding ${id}`, viewerDidAuthor: false }] },
                })),
              },
            },
          },
        },
      };
    if (graphqlWith(args, 'node(id:'))
      return {
        data: {
          node: { comments: { pageInfo: { hasNextPage: false, endCursor: null }, nodes: [] } },
        },
      };
    if (graphqlWith(args, 'mutation')) return { data: { done: {} } };
    // GitHub's REST listings: 100 a page, `page` counted from 1.
    const page = <T>(list: T[]) => {
      const n = Number(/[?&]page=(\d+)/.exec(joined)?.[1] ?? 'missing');
      if (!Number.isInteger(n)) throw new Error(`no page in ${joined}`);
      return list.slice((n - 1) * 100, n * 100);
    };
    if (joined.includes('/actions/runs?head_sha='))
      return { total_count: (w.runs ?? []).length, workflow_runs: page(w.runs ?? []) };
    const jobs = /actions\/runs\/(\d+)\/jobs/.exec(joined)?.[1];
    if (jobs !== undefined) {
      const list = w.jobs?.[jobs] ?? [];
      return { total_count: list.length, jobs: page(list) };
    }
    if (joined.startsWith('run view')) return w.log ?? '';
    if (joined.startsWith('pr merge') || joined.startsWith('run rerun')) return '';
    throw new Error(`unexpected gh ${joined}`);
  };
}

const called = (calls: string[][], start: string) =>
  calls.filter((args) => args.join(' ').startsWith(start));

describe('bin/pr wait', () => {
  it('exits with its own code when the head moves', async () => {
    const fake = fakeGh(github({ head: OTHER, checks: [run('Build', null, 'in_progress')] }));
    const code = await wait(fake.deps, REPO, 7, { sha: HEAD, timeoutMs: 3_600_000 });
    expect(code).toBe(EXIT.headMoved);
    expect(fake.out).toEqual([`HEAD MOVED: #7 is at ${OTHER} now, not ${HEAD}`]);
  });

  it('polls every minute until every check ended and the review spoke, then reports', async () => {
    let polls = 0;
    const fake = fakeGh(
      github(() =>
        polls++ < 2
          ? { checks: [run('Build'), run('developerz.ai review', null, 'queued')] }
          : { threads: [{ id: 'T1' }] },
      ),
    );
    const code = await wait(fake.deps, REPO, 7, { timeoutMs: 3_600_000 });
    expect(fake.slept).toEqual([POLL_MS, POLL_MS]);
    expect(fake.out).toEqual([
      'OPEN THREADS: 1',
      'T1 a.cpp:1',
      '   finding T1',
      `MERGE STATE CLEAN ${HEAD}`,
    ]);
    expect(code).toBe(EXIT.refused);
  });

  it('stops at a failed aggregate, and prints what is not green with the ci digest', async () => {
    const fake = fakeGh(
      github({
        checks: [
          run('Unit', 'failure'),
          run('Aggregate CI', 'failure'),
          run('Slow', null, 'in_progress'),
        ],
        runs: [{ id: 11, name: 'CI', status: 'completed', conclusion: 'failure', html_url: 'u' }],
        jobs: {
          '11': [
            { id: 5, name: 'Unit', status: 'completed', conclusion: 'failure', html_url: 'j' },
          ],
        },
        log: 'CI\tTest\t2026-01-01T00:00:00Z ✖  `ctest --preset dev` exited 8\n',
      }),
    );
    const code = await wait(fake.deps, REPO, 7, { sha: HEAD, timeoutMs: 60_000 });
    expect(code).toBe(EXIT.refused);
    expect(fake.slept).toEqual([]);
    expect(fake.out).toContain('NOT GREEN Unit COMPLETED FAILURE');
    expect(fake.out).toContain('NOT GREEN Slow IN_PROGRESS -');
    expect(fake.out).toContain('✖ CI / Unit — failure — j');
    expect(fake.out).toContain('   ✖  `ctest --preset dev` exited 8');
  });

  it('exits with its own code when a push lands between the green snapshot and the report', async () => {
    const reads = () => called(fake.calls, 'pr view').length;
    // The first read is green on HEAD; the report's own read sees the push.
    const fake = fakeGh(github(() => (reads() <= 1 ? {} : { head: OTHER })));
    expect(await wait(fake.deps, REPO, 7, { sha: HEAD, timeoutMs: 3_600_000 })).toBe(
      EXIT.headMoved,
    );
    expect(fake.out.at(-1)).toBe(`HEAD MOVED: #7 is at ${OTHER} now, not ${HEAD}`);
    expect(fake.out.join('\n')).not.toContain('MERGE STATE');
  });

  it('judges from the final read: an Aggregate CI that failed after the green one is red', async () => {
    const reads = () => called(fake.calls, 'pr view').length;
    const failed = [run('Build'), run('developerz.ai review'), run('Aggregate CI', 'failure')];
    const fake = fakeGh(github(() => (reads() <= 1 ? {} : { checks: failed })));
    expect(await wait(fake.deps, REPO, 7, { sha: HEAD, timeoutMs: 3_600_000 })).toBe(EXIT.refused);
    expect(fake.out[0]).toBe('NOT GREEN Aggregate CI COMPLETED FAILURE');
    expect(fake.out.at(-1)).toBe(`MERGE STATE CLEAN ${HEAD}`);
  });

  it('times out with its own code', async () => {
    const fake = fakeGh(github({ checks: [run('Build', null, 'queued')] }));
    expect(await wait(fake.deps, REPO, 7, { timeoutMs: 3 * POLL_MS })).toBe(EXIT.timedOut);
    expect(fake.slept).toHaveLength(3);
  });
});

describe('bin/pr merge', () => {
  it('refuses when the merge state is not CLEAN, and merges nothing', async () => {
    const fake = fakeGh(github({ mergeState: 'BLOCKED' }));
    expect(await merge(fake.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
    expect(fake.out).toEqual(['NOT MERGING #7: merge state is BLOCKED, not CLEAN']);
    expect(called(fake.calls, 'pr merge')).toEqual([]);
  });

  it('refuses while a thread is open, even when CLEAN', async () => {
    const fake = fakeGh(github({ threads: [{ id: 'T1' }, { id: 'T2', resolved: true }] }));
    expect(await merge(fake.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
    expect(fake.out.at(-1)).toBe('NOT MERGING #7: 1 review thread(s) open');
    expect(called(fake.calls, 'pr merge')).toEqual([]);
  });

  it('squash-merges a CLEAN PR at exactly its head', async () => {
    const fake = fakeGh(github({}));
    expect(await merge(fake.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.ok);
    expect(called(fake.calls, 'pr merge')).toEqual([
      ['pr', 'merge', '7', '--repo', 'acme/widget', '--squash', '--match-head-commit', HEAD],
    ]);
  });

  it('refuses a CLEAN PR whose checks never reported', async () => {
    const fake = fakeGh(github({ checks: [] }));
    expect(await merge(fake.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
    expect(fake.out).toEqual(['NOT MERGING #7: no check has reported on this head']);
    expect(called(fake.calls, 'pr merge')).toEqual([]);
  });

  it('refuses a CLEAN PR until Aggregate CI succeeded and the review completed', async () => {
    const pending = fakeGh(
      github({ checks: [run('Build'), run('Aggregate CI', null, 'in_progress')] }),
    );
    expect(await merge(pending.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
    expect(pending.out).toEqual(['NOT MERGING #7: Aggregate CI is IN_PROGRESS, not SUCCESS']);
    const unreviewed = fakeGh(github({ checks: [run('Build'), run('Aggregate CI')] }));
    expect(await merge(unreviewed.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
    expect(unreviewed.out).toEqual(['NOT MERGING #7: developerz.ai review has not completed']);
    expect(called([...pending.calls, ...unreviewed.calls], 'pr merge')).toEqual([]);
  });

  it('refuses a review that was skipped or neutral: only SUCCESS is a pass', async () => {
    for (const verdict of ['skipped', 'neutral']) {
      const fake = fakeGh(
        github({
          checks: [run('Build'), run('developerz.ai review', verdict), run('Aggregate CI')],
        }),
      );
      expect(await merge(fake.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
      expect(fake.out).toEqual([
        `NOT MERGING #7: developerz.ai review is ${verdict.toUpperCase()}, not SUCCESS`,
      ]);
      expect(called(fake.calls, 'pr merge')).toEqual([]);
    }
  });

  it('--wait does not merge when the deadline passes during the thread lookup', async () => {
    const fake = fakeGh((args) => {
      if (graphqlWith(args, 'reviewThreads')) fake.advance(2_000);
      return github({})(args);
    });
    expect(await merge(fake.deps, REPO, 7, { wait: true, timeoutMs: 1_000 })).toBe(EXIT.timedOut);
    expect(called(fake.calls, 'pr merge')).toEqual([]);
  });

  it('--wait refuses a failed Aggregate CI that a CLEAN state would let through', async () => {
    const fake = fakeGh(
      github({ checks: [run('developerz.ai review'), run('Aggregate CI', 'failure')] }),
    );
    expect(await merge(fake.deps, REPO, 7, { wait: true, timeoutMs: 3_600_000 })).toBe(
      EXIT.refused,
    );
    expect(called(fake.calls, 'pr merge')).toEqual([]);
  });

  it('--wait never sleeps past its timeout, nor merges after it', async () => {
    const reads = () => called(fake.calls, 'pr view').length;
    const fake = fakeGh(
      github(() => (reads() <= 1 ? { checks: [run('Build', null, 'queued'), ...GREEN] } : {})),
    );
    expect(await merge(fake.deps, REPO, 7, { wait: true, timeoutMs: 1_000 })).toBe(EXIT.timedOut);
    expect(fake.slept).toEqual([1_000]);
    expect(called(fake.calls, 'pr merge')).toEqual([]);
  });

  it('--wait polls until CLEAN, then merges', async () => {
    const polls = () => called(fake.calls, 'pr view').length;
    const fake = fakeGh(github(() => (polls() <= 2 ? { mergeState: 'BLOCKED' } : {})));
    expect(await merge(fake.deps, REPO, 7, { wait: true, timeoutMs: 3_600_000 })).toBe(EXIT.ok);
    expect(fake.slept).toEqual([POLL_MS, POLL_MS]);
    expect(called(fake.calls, 'pr merge')).toHaveLength(1);
  });

  it('--wait stops at a failed check instead of waiting for CLEAN', async () => {
    const fake = fakeGh(github({ mergeState: 'BLOCKED', checks: [run('Unit', 'failure')] }));
    expect(await merge(fake.deps, REPO, 7, { wait: true, timeoutMs: 3_600_000 })).toBe(
      EXIT.refused,
    );
    expect(fake.out).toEqual(['NOT MERGING #7: check(s) failed: Unit FAILURE']);
    expect(fake.slept).toEqual([]);
  });
});

describe('bin/pr ci', () => {
  const world = (status = 'completed'): World => ({
    runs: [
      {
        id: 11,
        name: 'Micro',
        status,
        conclusion: status === 'completed' ? 'failure' : null,
        html_url: 'r11',
      },
      { id: 12, name: 'CI', status: 'completed', conclusion: 'success', html_url: 'r12' },
    ],
    jobs: {
      '11': [
        { id: 5, name: 'Micro gate', status: 'completed', conclusion: 'failure', html_url: 'j5' },
        { id: 6, name: 'Build', status: 'completed', conclusion: 'success', html_url: 'j6' },
      ],
      '12': [{ id: 7, name: 'Unit', status: 'completed', conclusion: 'success', html_url: 'j7' }],
    },
    log: readFileSync(join(import.meta.dir, 'fixtures/ci-logs/micro-gate.log'), 'utf8'),
  });

  it("digests each failed job of the head's runs and saves the re-pin block", async () => {
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-pr-ci-'));
    try {
      const fake = fakeGh(github(world()));
      expect(await ciReport(fake.deps, REPO, 7, { rerun: false, saveDir: dir })).toBe(1);
      expect(fake.calls[1]).toEqual([
        'api',
        `repos/acme/widget/actions/runs?head_sha=${HEAD}&per_page=100&page=1`,
      ]);
      expect(called(fake.calls, 'run view')).toEqual([
        ['run', 'view', '11', '--repo', 'acme/widget', '--job', '5', '--log-failed'],
      ]);
      expect(fake.out[0]).toBe(`CI on ${HEAD}: 2 workflow run(s), 1 failed, 0 still running`);
      expect(fake.out).toContain('✖ Micro / Micro gate — failure — j5');
      expect(fake.out).toContain(
        '   | types_python.allocs | 89023 | 13524 | -84.8% | ±2% | improved (re-pin) |',
      );
      const saved = join(dir, '11-5-repin-1.json');
      expect(fake.out.slice(-2)).toEqual([
        `   re-pin block saved: ${saved}`,
        `   it replaces bench/baselines/micro.json: cp ${saved} bench/baselines/micro.json`,
      ]);
      expect(JSON.parse(readFileSync(saved, 'utf8')).corpus).toBe('micro');
      expect(called(fake.calls, 'run rerun')).toEqual([]);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('follows the pages of a run with more than 100 jobs', async () => {
    const jobs = Array.from({ length: 101 }, (_, i) => ({
      id: 100 + i,
      name: `shard ${i}`,
      status: 'completed',
      conclusion: i === 100 ? 'failure' : 'success',
      html_url: `j${i}`,
    }));
    const fake = fakeGh(github({ ...world(), jobs: { '11': jobs }, log: '' }));
    expect(await ciReport(fake.deps, REPO, 7, { rerun: false, sha: OTHER })).toBe(1);
    expect(fake.out).toContain('✖ Micro / shard 100 — failure — j100');
    expect(called(fake.calls, 'api repos/acme/widget/actions/runs/11/jobs')).toHaveLength(2);
  });

  it('names a re-pin target the log made up as data, never as a command', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-pr-ci-'));
    try {
      const hostile = world().log?.replace(
        'bench/baselines/micro.json',
        'bench/baselines/nope.json',
      );
      const fake = fakeGh(github({ ...world(), log: hostile as string }));
      await ciReport(fake.deps, REPO, 7, { rerun: false, saveDir: dir });
      expect(fake.out.at(-1)).toBe(
        '   it names no file of bench/baselines/ as its baseline: compare it by hand',
      );
      expect(fake.out.join('\n')).not.toContain('cp ');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('--rerun-failed reruns a finished run and refuses one still running', async () => {
    const done = fakeGh(github({ ...world(), log: '' }));
    await ciReport(done.deps, REPO, 7, { rerun: true, sha: OTHER });
    expect(called(done.calls, 'run rerun')).toEqual([
      ['run', 'rerun', '11', '--repo', 'acme/widget', '--failed'],
    ]);
    const running = fakeGh(github({ ...world('in_progress'), log: '' }));
    await ciReport(running.deps, REPO, 7, { rerun: true, sha: OTHER });
    expect(called(running.calls, 'run rerun')).toEqual([]);
    expect(running.out.at(-1)).toContain('NOT RERUN Micro (11): still in_progress');
  });

  it('--full prints one whole job log, cleaned', async () => {
    const fake = fakeGh(github({ ...world(), log: 'CI\tStep\t2026-01-01T00:00:00Z hello\n' }));
    expect(await ciReport(fake.deps, REPO, 7, { rerun: false, full: 'Unit' })).toBe(0);
    expect(called(fake.calls, 'run view')).toEqual([
      ['run', 'view', '12', '--repo', 'acme/widget', '--job', '7', '--log'],
    ]);
    expect(fake.out).toEqual(['hello', '']);
  });
});

describe('bin/pr main', () => {
  const withFile = async (text: string, argv: (file: string) => string[], world: World) => {
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-pr-'));
    try {
      writeFileSync(join(dir, 'replies'), text);
      const fake = fakeGh(github(world));
      return { fake, code: await main(argv(join(dir, 'replies')), fake.deps) };
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  };

  it('reply refuses a bogus id before posting anything, also in a dry run', async () => {
    const { fake, code } = await withFile(
      'T1\tfixed\nPRRT_bogus\tthanks\n',
      (file) => ['reply', '7', file, '--dry-run'],
      { threads: [{ id: 'T1' }] },
    );
    expect(code).toBe(EXIT.refused);
    expect(fake.err[0]).toBe('✖  line 2: PRRT_bogus is not a review thread of PR #7');
    expect(fake.calls.some((args) => graphqlWith(args, 'mutation'))).toBe(false);
  });

  it('reply posts and resolves, prints the summary, exits 1 when one failed', async () => {
    const { fake, code } = await withFile(
      'T1\tfixed\nT2\talso\nT3\tdone\n',
      (file) => ['reply', '7', file, '--repo', 'acme/widget'],
      { threads: [{ id: 'T1' }, { id: 'T2' }, { id: 'T3', resolved: true }] },
    );
    expect(code).toBe(EXIT.ok);
    expect(fake.out.at(-1)).toBe('2 posted+resolved, 1 skipped, 0 failed');
    expect(called(fake.calls, 'repo view')).toEqual([]);

    const broken = fakeGh((args) =>
      graphqlWith(args, 'addPullRequest') && args.includes('t=T2')
        ? failure('GraphQL: something forbidden')
        : github({ threads: [{ id: 'T1' }, { id: 'T2' }] })(args),
    );
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-pr-'));
    try {
      writeFileSync(join(dir, 'r'), 'T1\tfixed\nT2\talso\n');
      expect(await main(['reply', '7', join(dir, 'r')], broken.deps)).toBe(EXIT.failed);
      expect(broken.out).toContain('1 posted+resolved, 0 skipped, 1 failed');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it("shows gh's stderr and exits 1 when gh fails", async () => {
    const fake = fakeGh(() => failure('gh: Could not resolve to a Repository', 1));
    expect(await main(['threads', '7'], fake.deps)).toBe(EXIT.failed);
    expect(fake.err[0]).toContain('gh repo view --json nameWithOwner');
    expect(fake.err[0]).toContain('Could not resolve to a Repository');
  });

  it('threads --template writes the replies skeleton and refuses to overwrite one', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-pr-'));
    try {
      const file = join(dir, 'replies');
      const fake = fakeGh(github({ threads: [{ id: 'T1' }, { id: 'T2', resolved: true }] }));
      expect(await main(['threads', '7', '--template', file], fake.deps)).toBe(EXIT.ok);
      expect(readFileSync(file, 'utf8')).toContain('# a.cpp:1 — finding T1\nT1\t\n');
      expect(readFileSync(file, 'utf8')).not.toContain('T2');
      expect(fake.out[0]).toBe('OPEN THREADS: 1');
      writeFileSync(file, 'T1\thalf-written reply\n');
      expect(await main(['threads', '7', '--template', file], fake.deps)).toBe(EXIT.failed);
      expect(fake.err.at(-1)).toContain('exists; delete it or name another file');
      expect(readFileSync(file, 'utf8')).toBe('T1\thalf-written reply\n');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});

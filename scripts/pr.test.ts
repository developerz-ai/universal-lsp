import { describe, expect, it } from 'bun:test';
import { readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { failure, fakeGh, graphqlWith } from './lib/gh-fake.ts';
import { EXIT, merge, POLL_MS, wait } from './lib/pr-checks.ts';
import { BASE, called, GREEN, github, HEAD, OTHER, REPO, run, type World } from './lib/pr-world.ts';
import { scratchDir } from './lib/scratch.ts';
import { HELD_ENV } from './lib/tree-lock.ts';
import { main } from './pr.ts';

describe('bin/pr wait', () => {
  // GitHub does not promise an order: the old verdict of a re-run may be listed last.
  it('goes by the review that began last, however they are listed', async () => {
    const review = (minute: number, conclusion: string | null, status = 'completed') => ({
      ...run('developerz.ai review', conclusion, status),
      startedAt: minute === 0 ? '0001-01-01T00:00:00Z' : `2026-01-01T00:0${minute}:00Z`,
    });
    const ended = [run('Build'), run('Aggregate CI')];
    const neutral = fakeGh(
      github({ checks: [...ended, review(2, 'neutral'), review(1, 'success')] }),
    );
    expect(await merge(neutral.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
    expect(neutral.out.join('\n')).toContain('the review was skipped');
    const queued = fakeGh(
      github({ checks: [...ended, review(0, null, 'queued'), review(1, 'success')] }),
    );
    expect(await merge(queued.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
    expect(queued.out.join('\n')).toContain('developerz.ai review has not completed');
  });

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

  it('exits 4 when a push lands while the ci digest is fetched', async () => {
    const reads = () => called(fake.calls, 'pr view').length;
    const failed = [run('developerz.ai review'), run('Aggregate CI', 'failure')];
    const fake = fakeGh((args) => {
      // The push lands while the failed job's log is read.
      const pushed = called(fake.calls, 'run view').length > 0;
      return github({
        checks: failed,
        head: pushed ? OTHER : HEAD,
        runs: [{ id: 11, name: 'CI', status: 'completed', conclusion: 'failure', html_url: 'u' }],
        jobs: {
          '11': [{ id: 5, name: 'Agg', status: 'completed', conclusion: 'failure', html_url: 'j' }],
        },
        log: '',
      })(args);
    });
    expect(await wait(fake.deps, REPO, 7, { sha: HEAD, timeoutMs: 3_600_000 })).toBe(
      EXIT.headMoved,
    );
    expect(reads()).toBeGreaterThan(2);
    expect(fake.out.at(-1)).toBe(`HEAD MOVED: #7 is at ${OTHER} now, not ${HEAD}`);
    expect(fake.out.join('\n')).not.toContain('MERGE STATE');
  });

  // The aggregate is a job behind all others, so GitHub lists it when they have ended: between two
  // of them every check there is has ended, and a review that was skipped at once is one.
  it('waits for Aggregate CI when every check there is so far ended, and says so once', async () => {
    let polls = 0;
    const fake = fakeGh(
      github(() => (polls++ < 2 ? { checks: [run('Build'), run('developerz.ai review')] } : {})),
    );
    expect(await wait(fake.deps, REPO, 7, { timeoutMs: 3_600_000 })).toBe(EXIT.ok);
    expect(fake.slept).toEqual([POLL_MS, POLL_MS]);
    expect(fake.out.filter((line) => line.includes('Aggregate CI has not reported'))).toHaveLength(
      1,
    );
  });

  it('says at once that the review was skipped and why, waits for CI, and is not done', async () => {
    const skipped = run('developerz.ai review', 'neutral');
    const says = `the review was skipped for ${HEAD}: opened by the bot account x[bot]`;
    let slept = 0;
    const fake = fakeGh(
      github(() => ({
        reviewTitle: 'Not reviewed: opened by the bot account x[bot]',
        checks: [skipped, slept < 2 ? run('Build', null, 'in_progress') : run('Aggregate CI')],
      })),
    );
    const deps = {
      ...fake.deps,
      sleep: async (ms: number) => {
        expect(fake.out).toEqual([says]);
        slept += 1;
        await fake.deps.sleep(ms);
      },
    };
    expect(await wait(deps, REPO, 7, { timeoutMs: 3_600_000 })).toBe(EXIT.refused);
    expect(slept).toBe(2);
    expect(fake.out.slice(1)).toEqual(['OPEN THREADS: 0', says, `MERGE STATE CLEAN ${HEAD}`]);
  });

  it('ends at a conflict, for which GitHub starts no CI, with what there is to read', async () => {
    const fake = fakeGh(
      github({ mergeState: 'DIRTY', checks: [run('CodeQL')], threads: [{ id: 'T1' }] }),
    );
    expect(await wait(fake.deps, REPO, 7, { timeoutMs: 3_600_000 })).toBe(EXIT.refused);
    expect(fake.slept).toEqual([]);
    expect(fake.out).toContain('T1 a.cpp:1');
    expect(fake.out.slice(-2)).toEqual([
      '#7 conflicts with main: no CI runs until that is solved',
      `MERGE STATE DIRTY ${HEAD}`,
    ]);
  });

  it('prints what a review found and opened no thread for: it is in its text alone', async () => {
    const review = (login: string, commit_id: string, state: string, body: string) => ({
      commit_id,
      state,
      body,
      user: { login },
    });
    const text =
      '<!-- machine\n data -->\n\nNo blocking problems found.\n\n<details><summary>1 non-blocking ' +
      'finding(s)</summary>\n\n- `a.cpp:79` **minor** The depth cutoff.\n\n</details>\n<!-- end -->';
    const fake = fakeGh(
      github({
        reviews: [
          // More than a page of answers to threads, which say nothing themselves.
          ...Array.from({ length: 100 }, () => review('dev', HEAD, 'COMMENTED', '')),
          review('rev[bot]', OTHER, 'COMMENTED', 'Not an approval.'),
          review('rev[bot]', HEAD, 'APPROVED', text),
          review('rev[bot]', HEAD, 'COMMENTED', '<!-- an answer -->'),
          // What is left of a tag that holds another is one too.
          review('someone', OTHER, 'CHANGES_REQUESTED', 'Say <sub<!-- a -->>why.'),
        ],
      }),
    );
    expect(await wait(fake.deps, REPO, 7, { timeoutMs: 3_600_000 })).toBe(EXIT.ok);
    expect(fake.out).toEqual([
      'OPEN THREADS: 0',
      `REVIEW by rev[bot] of ${HEAD.slice(0, 8)}: APPROVED`,
      '   No blocking problems found.',
      '   1 non-blocking finding(s)',
      '   - `a.cpp:79` **minor** The depth cutoff.',
      `REVIEW by someone of ${OTHER.slice(0, 8)}, not the head: CHANGES_REQUESTED`,
      '   Say why.',
      `MERGE STATE CLEAN ${HEAD}`,
    ]);
  });

  it.each(['skipped', 'neutral'])('takes no %s CI for a green one, as merge does', async (how) => {
    const checks = [run('Aggregate CI', how), run('developerz.ai review')];
    const fake = fakeGh(github({ checks }));
    expect(await wait(fake.deps, REPO, 7, { timeoutMs: 3_600_000 })).toBe(EXIT.refused);
    expect(fake.out).toContain(`Aggregate CI is ${how.toUpperCase()}, not SUCCESS`);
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

  it('merges a release PR as any other, unless its base has gone on without it', async () => {
    const branch = 'release-please--branches--main--components--ulsp';
    const late = fakeGh(github({ branch, behind: 2 }));
    for (const wait of [false, true])
      expect(await merge(late.deps, REPO, 7, { wait, timeoutMs: 60_000 })).toBe(EXIT.refused);
    expect(late.out[0]).toBe(
      'NOT MERGING #7: 2 commit(s) of main are newer than this release PR, and no changelog would have them. Fix: bin/release pr',
    );
    expect(called(late.calls, 'pr merge')).toEqual([]);
    // Any other PR may be behind: what it lacks is in the next changelog.
    const graphLite = branch.replace('ulsp', 'graph-lite'); // its deep checks run at its tag
    for (const { deps } of [fakeGh(github({ branch: graphLite })), fakeGh(github({ behind: 2 }))])
      expect(await merge(deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.ok);
  });

  describe('of a release PR of ulsp', () => {
    const branch = 'release-please--branches--main--components--ulsp';
    const deepRun = (head_sha: string, conclusion: string | null = 'success') => ({
      ...{ head_sha, conclusion, status: conclusion === null ? 'in_progress' : 'completed' },
    });
    const same = async (sha: string) => [sha, OTHER]; // OTHER: a release of graph-lite is all between
    const options = { wait: false, timeoutMs: 0, same };
    const merging = async (deep: World['deep'], more = {}) => {
      const fake = fakeGh(github({ branch, ...(deep && { deep }) }));
      const code = await merge(fake.deps, REPO, 7, { ...options, ...more });
      return { code, said: fake.out.join('\n'), merged: called(fake.calls, 'pr merge').length };
    };

    it('merges what the deep checks passed, on its base or on the same code under it', async () => {
      for (const sha of [BASE, OTHER]) {
        const { code, said } = await merging([deepRun(sha), deepRun(BASE, 'failure')]);
        expect(code).toBe(EXIT.ok);
        expect(said).toContain(`the deep checks passed on ${sha.slice(0, 9)}, which is this code`);
      }
    });

    it('says what came to main while they ran, and does not merge: they are void', async () => {
      const { code, said, merged } = await merging([deepRun('d'.repeat(40))]);
      expect({ code, merged }).toEqual({ code: EXIT.refused, merged: 0 });
      expect(said).toBe(
        'NOT MERGING #7: nobody ran the deep checks on ccccccccc, which this release would ship: they ' +
          'were green on ddddddddd, and 1 commit(s) came to main since:\n   ccccccccc test: it came late\n' +
          '   Fix: gh workflow run deep.yml --ref main, an hour, and this command once more',
      );
      expect((await merging(undefined)).said).toContain(
        'ship: they were never green on main. Fix:',
      );
    });

    it('does not merge where they are red, and says how to ask again', async () => {
      const { code, said, merged } = await merging([deepRun(BASE, 'failure')]);
      expect({ code, merged }).toEqual({ code: EXIT.refused, merged: 0 });
      expect(said).toContain(
        '"Deep checks" is failure on ccccccccc, which this release would ship.',
      );
      expect(said).toContain('gh run rerun 0 --failed');
    });

    it('waits for them with --wait, and says that they run without', async () => {
      const now = await merging([deepRun(BASE, null)]);
      expect(now).toMatchObject({ code: EXIT.refused, merged: 0 });
      expect(now.said).toContain('the deep checks still run on ccccccccc');
      let polls = 0;
      const world = () => ({ branch, deep: [deepRun(BASE, polls < 3 ? null : 'success')] });
      const fake = fakeGh((args) => {
        if (args.join(' ').includes('deep.yml')) polls += 1;
        return github(world())(args);
      });
      const waits = { ...options, wait: true, timeoutMs: 3_600_000 };
      expect(await merge(fake.deps, REPO, 7, waits)).toBe(EXIT.ok);
      expect(fake.slept.length).toBeGreaterThan(0);
    });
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

  it('refuses a review that was skipped or neutral, also with --wait: only SUCCESS is a pass', async () => {
    for (const verdict of ['skipped', 'neutral']) {
      const fake = fakeGh(
        github({
          checks: [run('Build'), run('developerz.ai review', verdict), run('Aggregate CI')],
        }),
      );
      const options = { wait: verdict === 'skipped', timeoutMs: 3_600_000 };
      expect(await merge(fake.deps, REPO, 7, options)).toBe(EXIT.refused);
      expect(fake.slept).toEqual([]);
      expect(fake.out).toEqual([
        `NOT MERGING #7: the review was skipped for ${HEAD}: ${verdict.toUpperCase()}, with no reason given`,
      ]);
      expect(called(fake.calls, 'pr merge')).toEqual([]);
    }
  });

  it('re-reads the checks after the thread lookup: a rerun started meanwhile stops the merge', async () => {
    const looked = () => fake.calls.some((args) => graphqlWith(args, 'reviewThreads'));
    const rerun = [run('developerz.ai review'), run('Aggregate CI', null, 'in_progress')];
    const fake = fakeGh((args) => github(looked() ? { checks: rerun } : {})(args));
    expect(await merge(fake.deps, REPO, 7, { wait: false, timeoutMs: 0 })).toBe(EXIT.refused);
    expect(fake.out).toEqual(['NOT MERGING #7: Aggregate CI is IN_PROGRESS, not SUCCESS']);
    expect(called(fake.calls, 'pr merge')).toEqual([]);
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
      github(() => (reads() <= 2 ? { checks: [run('Build', null, 'queued'), ...GREEN] } : {})),
    );
    expect(await merge(fake.deps, REPO, 7, { wait: true, timeoutMs: 1_000 })).toBe(EXIT.timedOut);
    expect(fake.slept).toEqual([1_000]);
    expect(called(fake.calls, 'pr merge')).toEqual([]);
  });

  it('--wait polls until CLEAN, then merges', async () => {
    const polls = () => called(fake.calls, 'pr view').length;
    // Two reads a poll: the poll's own, and decide's after the thread lookup.
    const fake = fakeGh(github(() => (polls() <= 4 ? { mergeState: 'BLOCKED' } : {})));
    expect(await merge(fake.deps, REPO, 7, { wait: true, timeoutMs: 3_600_000 })).toBe(EXIT.ok);
    expect(fake.slept).toEqual([POLL_MS, POLL_MS]);
    expect(called(fake.calls, 'pr merge')).toHaveLength(1);
  });

  it('takes a cancelled check for what the run that cancelled it says, and for no more', async () => {
    const title = (conclusion: string | null, minute: number, workflowName = 'PR title') => ({
      ...run('Title', conclusion, conclusion === null ? 'in_progress' : 'completed'),
      workflowName,
      startedAt: `2026-01-01T00:0${minute}:00Z`,
    });
    const merged = async (...checks: unknown[]) => {
      const fake = fakeGh(github({ checks: [...GREEN, ...checks] }));
      const code = await merge(fake.deps, REPO, 7, { wait: false, timeoutMs: 0 });
      return code === EXIT.ok || fake.out.at(-1);
    };
    expect(await merged(title('cancelled', 1), title('success', 2))).toBe(true);
    expect(await merged(title('success', 2), title('cancelled', 1))).toBe(true);
    const cancelled = 'NOT MERGING #7: check(s) failed: Title CANCELLED';
    expect(await merged(title('cancelled', 1))).toBe(cancelled);
    expect(await merged(title('success', 1), title('cancelled', 2))).toBe(cancelled);
    expect(await merged(title('cancelled', 1), title('success', 2, 'Other'))).toBe(cancelled);
    expect(await merged(title('failure', 1), title('success', 2))).toContain('Title FAILURE');
    expect(await merged(title('cancelled', 1), title(null, 2))).toContain('still running');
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

describe('bin/pr main', () => {
  const withFile = async (text: string, argv: (file: string) => string[], world: World) => {
    const dir = scratchDir('ulsp-pr-').dir;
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
    const dir = scratchDir('ulsp-pr-').dir;
    try {
      writeFileSync(join(dir, 'r'), 'T1\tfixed\nT2\talso\n');
      expect(await main(['reply', '7', join(dir, 'r')], broken.deps)).toBe(EXIT.failed);
      expect(broken.out).toContain('1 posted+resolved, 0 skipped, 1 failed');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('a second reply waits for the first, then reads the threads again and skips what it resolved', async () => {
    const dir = scratchDir('ulsp-pr-').dir;
    const inherited = process.env[HELD_ENV];
    delete process.env[HELD_ENV]; // bin/check may run this holding locks of its own.
    const world: World = { threads: [{ id: 'T1' }] };
    const fake = fakeGh(github(() => world));
    // The first run: another process holding PR 7's reply lock until its stdin closes.
    const first = Bun.spawn(
      [
        process.execPath,
        '-e',
        `import { lockTree } from ${JSON.stringify(`${import.meta.dir}/lib/tree-lock.ts`)};
         using lock = await lockTree('pr-reply-7', 'bin/pr reply 7', ${JSON.stringify(fake.deps.lockRoot)});
         console.log('held'); await Bun.stdin.text();`,
      ],
      { env: { ...process.env, [HELD_ENV]: '' }, stdin: 'pipe', stdout: 'pipe', stderr: 'pipe' },
    );
    try {
      writeFileSync(join(dir, 'r'), 'T1\tfixed in a different way\n');
      const out = first.stdout.getReader();
      expect(new TextDecoder().decode((await out.read()).value)).toBe('held\n');
      const second = main(['reply', '7', join(dir, 'r'), '--repo', 'acme/widget'], fake.deps);
      expect(await Promise.race([second, Bun.sleep(400)])).toBeUndefined();
      // Waiting, it has read nothing: its plan will be made under the lock.
      expect(fake.calls).toEqual([]);
      world.threads = [{ id: 'T1', resolved: true }]; // what the first run did
      first.stdin.end();
      expect(await second).toBe(EXIT.ok);
      expect(fake.calls.some((args) => graphqlWith(args, 'mutation'))).toBe(false);
      expect(fake.out.at(-1)).toBe('0 posted+resolved, 1 skipped, 0 failed');
    } finally {
      first.kill();
      if (inherited === undefined) delete process.env[HELD_ENV];
      else process.env[HELD_ENV] = inherited;
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('reply refuses on Windows, where nothing locks across processes, before reading anything', async () => {
    const fake = fakeGh(github({ threads: [{ id: 'T1' }] }));
    const deps = { ...fake.deps, platform: 'win32' as const };
    expect(await main(['reply', '7', 'replies', '--repo', 'acme/widget'], deps)).toBe(EXIT.refused);
    expect(fake.err.at(-1)).toContain('no lock across processes on Windows');
    expect(fake.err.at(-1)).toContain('Linux, macOS or WSL');
    expect(fake.calls).toEqual([]);
  });

  it("shows gh's stderr and exits 1 when gh fails", async () => {
    const fake = fakeGh(() => failure('gh: Could not resolve to a Repository', 1));
    expect(await main(['threads', '7'], fake.deps)).toBe(EXIT.failed);
    expect(fake.err[0]).toContain('gh repo view --json nameWithOwner');
    expect(fake.err[0]).toContain('Could not resolve to a Repository');
  });

  it('threads --template writes the replies skeleton and refuses to overwrite one', async () => {
    const dir = scratchDir('ulsp-pr-').dir;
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

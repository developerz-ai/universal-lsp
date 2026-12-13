import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { PORTABILITY_RUNNERS } from './lib/affected.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { MAX_TIDY_SHARDS } from './lib/tidy-scope.ts';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

/**
 * How CI splits the ASan + UBSan suite across jobs, and how big each ccache may
 * grow. Split from ci-parity.test.ts (one file, one job). Sharding is only safe
 * while the shards, together, still run every test: a shard that drops tests
 * reports green over tests that never ran, and nothing errors.
 */
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();

interface Step {
  id?: string;
  name?: string;
  uses?: string;
  if?: string;
  run?: string;
  env?: Record<string, string>;
  with?: Record<string, unknown>;
}
interface Job {
  name?: string;
  env?: Record<string, string>;
  steps: Step[];
  strategy?: { 'fail-fast'?: boolean; matrix: Record<string, unknown> };
}
const jobs = (Bun.YAML.parse(ci) as { jobs: Record<string, Job> }).jobs;
const sanitizers = jobs.sanitizers as Job;

const TEST_COMMAND = 'CTEST_PARALLEL_LEVEL="$(nproc)" ctest --preset asan -I "$SHARD,,$SHARDS"';

/** The test numbers `ctest -N -I <spec>` selects, from a throwaway project of `count` tests. */
async function striped(count: number, specs: string[]): Promise<number[][]> {
  const root = await mkdtemp(join(tmpdir(), 'ulsp-ctest-shards-'));
  try {
    const tests = Array.from({ length: count }, (_, i) => `add_test(NAME t${i} COMMAND true)`);
    await Bun.write(
      `${root}/src/CMakeLists.txt`,
      ['cmake_minimum_required(VERSION 3.24)', 'project(shards NONE)', 'enable_testing()', ...tests]
        .join('\n')
        .concat('\n'),
    );
    const configure = await run(['cmake', '-S', `${root}/src`, '-B', `${root}/build`]);
    if (configure.code !== 0) throw new Error(`cmake failed:\n${configure.stderr}`);
    return await Promise.all(
      specs.map(async (spec) => {
        const listed = await run(['ctest', '--test-dir', `${root}/build`, '-N', '-I', spec]);
        if (listed.code !== 0) throw new Error(`ctest -I ${spec} failed:\n${listed.stderr}`);
        return [...listed.stdout.matchAll(/Test +#(\d+):/g)].map((m) => Number(m[1]));
      }),
    );
  } finally {
    await rm(root, { recursive: true, force: true });
  }
}

describe('ASan + UBSan shards', () => {
  it('the matrix is 1..N and each shard runs every Nth test', () => {
    const shards = sanitizers.strategy?.matrix.shard as number[];
    expect(shards.length).toBeGreaterThan(1);
    expect(shards).toEqual(Array.from({ length: shards.length }, (_, i) => i + 1));
    // One red shard must not cancel the others' verdicts.
    expect(sanitizers.strategy?.['fail-fast']).toBe(false);

    const test = sanitizers.steps.find((s) => s.name === 'Test');
    expect(test?.run).toBe(TEST_COMMAND);
    expect(test?.if).toBeUndefined();
    // N comes from the matrix itself, so a shard added there is a stride changed here.
    expect(test?.env).toEqual({
      SHARD: '$' + '{{ matrix.shard }}',
      SHARDS: '$' + '{{ strategy.job-total }}',
    });
    expect(sanitizers.name).toBe(
      'ASan + UBSan ($' + '{{ matrix.shard }}/$' + '{{ strategy.job-total }})',
    );
  });

  it('`-I <shard>,,<shards>` runs every test exactly once across the shards', async () => {
    // Against ctest itself: a range spec misread (an end where the stride goes)
    // is exactly the silent shape — every shard green, most tests never run.
    const every = (count: number) => Array.from({ length: count }, (_, i) => i + 1);
    for (const count of [10, 1178]) {
      const selected = await striped(count, ['1,,4', '2,,4', '3,,4', '4,,4']);
      expect(selected.flat().sort((a, b) => a - b)).toEqual(every(count));
    }
    // Fewer tests than shards: ctest reads a start past the last test as "no
    // range" and runs everything. More runs, never fewer — the safe direction.
    const tiny = await striped(3, ['1,,4', '2,,4', '3,,4', '4,,4']);
    expect([...new Set(tiny.flat())].sort()).toEqual(every(3));
    expect(tiny[3]).toEqual(every(3));
  });

  it('exactly one shard saves the ccache archive they all built', () => {
    const saves = sanitizers.steps.filter((s) => s.uses?.startsWith('actions/cache/save@'));
    expect(saves).toHaveLength(1);
    expect(saves[0]?.if).toContain(' && strategy.job-index == 0 && ');
  });
});

describe('the job budget', () => {
  it('a full PR run stays within ~15 jobs, so other runs do not queue behind it', () => {
    // The org's free plan runs 20 jobs at once across every PR and release.
    // At 19 jobs per PR run another PR's CI sat pending until this one ended.
    // 13 plus the two portability cells at most (macOS and Windows for
    // graph-lite changes, Windows alone for other builds).
    const width = (job: Job) => {
      const matrix = job.strategy?.matrix ?? {};
      if (Array.isArray(matrix.shard)) return matrix.shard.length;
      if (job === jobs.portability) return PORTABILITY_RUNNERS.length;
      if (job === jobs.tidy) return MAX_TIDY_SHARDS;
      // The build cell list is chosen per event; a PR gets clang alone.
      if (job === jobs.build) return 1;
      expect(Object.keys(matrix)).toEqual([]);
      return 1;
    };
    const total = Object.values(jobs).reduce((sum, job) => sum + width(job), 0);
    expect(total).toBeLessThanOrEqual(15);
  });
});

describe('ccache size', () => {
  /** "1500M" / "2G" in MiB. */
  const mib = (size: string) => {
    const m = /^(\d+)([MG])$/.exec(size);
    if (!m) throw new Error(`CCACHE_MAXSIZE '${size}': expected <n>M or <n>G`);
    return Number(m[1]) * (m[2] === 'G' ? 1024 : 1);
  };
  const ccacheJobs = Object.entries(jobs).filter(([, job]) => job.env?.CCACHE_DIR !== undefined);

  it('every ccache job caps the cache above one full build of its tree', () => {
    // At 300M every cache sat at 100-113% full and evicted during the build the
    // objects it had restored: an ASan build hit 2-16% and took 9 minutes. The
    // archive main saves is what the cap leaves. Floors are twice one full,
    // compressed build of each tree (asan 269M, dev 121M), and for release what a
    // full cache proved too small: at 500M a PR with no C++ change still missed
    // 125 of 551 compiles, 21 evictions deep (run 49029383396).
    const floor: Record<string, number> = {
      build: 250,
      sanitizers: 540,
      release: 1000,
      portability: 600,
    };
    expect(ccacheJobs.map(([name]) => name).sort()).toEqual(Object.keys(floor).sort());
    for (const [name, job] of ccacheJobs) {
      expect(mib(job.env?.CCACHE_MAXSIZE ?? '')).toBeGreaterThanOrEqual(floor[name] as number);
    }
  });

  it('every ccache job reports evictions, so the next undersized cap is seen', () => {
    for (const [, job] of ccacheJobs) {
      const stats = job.steps.find((s) => s.id === 'ccache-stats');
      expect(stats?.run).toContain('cleanups_performed');
      expect(stats?.run).toContain('::warning::');
    }
  });
});

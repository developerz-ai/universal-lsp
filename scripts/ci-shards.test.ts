import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { PORTABILITY_RUNNERS } from './lib/affected.ts';
import { parseShard } from './lib/asan-shards.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { MAX_TIDY_SHARDS } from './lib/tidy-scope.ts';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

/**
 * How CI splits the dev and the ASan + UBSan suites across jobs, and how big
 * each ccache may grow. Split from ci-parity.test.ts (one file, one job).
 * Sharding is only safe while the shards, together, still run every test: a
 * shard that drops tests reports green over tests that never ran, and nothing
 * errors. The dev suite is striped by test (`ctest -I`); the ASan suite is
 * split by test binary, and scripts/lib/asan-shards.test.ts holds that plan.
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
  env?: Record<string, string | number>;
  steps: Step[];
  strategy?: { 'fail-fast'?: boolean; matrix: Record<string, unknown> };
}
const jobs = (Bun.YAML.parse(ci) as { jobs: Record<string, Job> }).jobs;
const sanitizers = jobs.sanitizers as Job;
const build = jobs.build as Job;

const DEV_TEST_COMMAND =
  'CTEST_PARALLEL_LEVEL="$(nproc)" ctest --preset dev -I "$SHARD,,$DEV_SHARDS"';
const ASAN_BUILD_COMMAND = 'bun run scripts/asan-shard.ts build "$SHARD"';
const ASAN_TEST_COMMAND =
  'CTEST_PARALLEL_LEVEL="$(nproc)" bun run scripts/asan-shard.ts test "$SHARD"';
const oneTo = (n: number) => Array.from({ length: n }, (_, i) => i + 1);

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

describe('dev suite shards', () => {
  it('the matrix is 1..DEV_SHARDS and each shard runs every Nth test', () => {
    // The stride is an env value, not `strategy.job-total`: the job's matrix is
    // compilers x shards, so its total is 2 on a pull request and 4 on main.
    const stride = Number(build.env?.DEV_SHARDS);
    expect(stride).toBeGreaterThan(1);
    expect(build.strategy?.matrix.shard).toEqual(oneTo(stride));
    expect(build.strategy?.['fail-fast']).toBe(false);

    const test = build.steps.find((s) => s.name === 'Test');
    expect(test?.run).toBe(DEV_TEST_COMMAND);
    expect(test?.if).toBeUndefined();
    expect(test?.env).toEqual({ SHARD: '$' + '{{ matrix.shard }}' });
    expect(build.name).toBe(
      `Build + test ($\{{ matrix.compiler }} $\{{ matrix.shard }}/${stride})`,
    );
    // Every shard builds the whole tree and checks its own tests' budget: no step
    // of the job is one shard's alone but the cache saves.
    const conditional = build.steps.filter((s) => s.if !== undefined);
    expect(conditional.map((s) => s.uses?.split('@')[0])).toEqual([
      'actions/cache/save',
      'actions/cache/save',
      'actions/cache/save',
    ]);
  });

  it('`-I <shard>,,<shards>` runs every test exactly once across the shards', async () => {
    // Against ctest itself: a range spec misread (an end where the stride goes)
    // is exactly the silent shape — every shard green, most tests never run.
    for (const count of [10, 1178]) {
      for (const specs of [
        ['1,,2', '2,,2'],
        ['1,,4', '2,,4', '3,,4', '4,,4'],
      ]) {
        const selected = await striped(count, specs);
        expect(selected.flat().sort((a, b) => a - b)).toEqual(oneTo(count));
      }
    }
    // Fewer tests than shards: ctest reads a start past the last test as "no
    // range" and runs everything. More runs, never fewer — the safe direction.
    const tiny = await striped(3, ['1,,4', '2,,4', '3,,4', '4,,4']);
    expect([...new Set(tiny.flat())].sort()).toEqual(oneTo(3));
    expect(tiny[3]).toEqual(oneTo(3));
  });

  it('one shard of each compiler saves its ccache archive, and one cell the shared entries', () => {
    const saves = build.steps.filter((s) => s.uses?.startsWith('actions/cache/save@'));
    const of = (path: string) => saves.filter((s) => s.with?.path === path);
    expect(of('.cache/ccache')).toHaveLength(1);
    expect(of('.cache/ccache')[0]?.if).toContain(' && matrix.shard == 1 && ');
    expect(of('.cache/ccache')[0]?.if).not.toContain('matrix.compiler');
    // The .debs and the dependency sources are one entry for every cell: two saving race.
    for (const save of saves.filter((s) => s.with?.path !== '.cache/ccache')) {
      expect(save.if).toContain(" && matrix.compiler == 'gcc' && matrix.shard == 1");
    }
    expect(saves).toHaveLength(3);
  });
});

describe('ASan + UBSan shards', () => {
  it('the matrix is 1..N and each shard builds and runs its part through the driver', () => {
    const shards = sanitizers.strategy?.matrix.shard as number[];
    expect(shards.length).toBeGreaterThan(1);
    expect(shards).toEqual(oneTo(shards.length));
    // One red shard must not cancel the others' verdicts.
    expect(sanitizers.strategy?.['fail-fast']).toBe(false);

    // N comes from the matrix itself, so a shard added there is a plan changed here.
    expect(sanitizers.env?.SHARD).toBe('$' + '{{ matrix.shard }}/$' + '{{ strategy.job-total }}');
    expect(parseShard(`${shards.at(-1)}/${shards.length}`).total).toBe(shards.length);
    expect(sanitizers.name).toBe(
      'ASan + UBSan ($' + '{{ matrix.shard }}/$' + '{{ strategy.job-total }})',
    );
    const index = (run: string) => sanitizers.steps.findIndex((s) => s.run === run);
    const order = [
      index('cmake --preset asan'),
      index(ASAN_BUILD_COMMAND),
      index(ASAN_TEST_COMMAND),
    ];
    expect(order).not.toContain(-1);
    expect(order).toEqual([...order].sort((a, b) => a - b));
    for (const at of order) expect(sanitizers.steps[at]?.if).toBeUndefined();
    // The driver is a script: the job installs Bun before it runs one.
    const bun = sanitizers.steps.findIndex((s) => s.uses?.startsWith('oven-sh/setup-bun@'));
    expect(bun).toBeGreaterThan(-1);
    expect(bun).toBeLessThan(order[1] as number);
  });

  it('the test step refuses a shard whose suites did not register', async () => {
    // The driver lists the shard's tests first (listingProblems): a binary that
    // was not built, or a filter that selects nothing of a suite, is a red shard.
    const driver = await Bun.file(`${REPO_ROOT}/scripts/asan-shard.ts`).text();
    const check = driver.indexOf('listingProblems(listed, chosen.owns)');
    expect(check).toBeGreaterThan(-1);
    expect(check).toBeLessThan(driver.indexOf('return attach(argv, REPO_ROOT, fds);'));
  });

  it('the whole-tree shard, and no other, saves the ccache archive', () => {
    // Shard 1 builds every object (scripts/lib/asan-shards.ts); the others' are a part.
    const saves = sanitizers.steps.filter((s) => s.uses?.startsWith('actions/cache/save@'));
    expect(saves).toHaveLength(1);
    expect(saves[0]?.if).toContain(' && strategy.job-index == 0 && ');
    expect(sanitizers.strategy?.matrix.shard).toHaveProperty('0', 1);
  });
});

describe('the job budget', () => {
  /** How many jobs each ci.yml job is on a pull request, with `tidy` tidy shards. */
  const prJobs = (tidy: number, portability: number) =>
    Object.values(jobs).reduce((sum, job) => {
      const matrix = job.strategy?.matrix ?? {};
      if (job === jobs.portability) return sum + portability;
      if (job === jobs.tidy) return sum + tidy;
      // The compiler list is chosen per event; a PR gets clang alone.
      const known = job === jobs.build ? ['compiler', 'shard'] : ['shard'];
      expect(Object.keys(matrix).filter((key) => !known.includes(key))).toEqual([]);
      return sum + (Array.isArray(matrix.shard) ? matrix.shard.length : 1);
    }, 0);

  it('an ordinary PR run is 14 jobs at most, and the widest fits the 20 the org may run', () => {
    // The org's free plan runs 20 jobs at once across every PR and release. At 19
    // jobs of 10 minutes each another PR's CI sat pending until this one ended;
    // these are under 3 minutes each with a warm cache. An ordinary change lints
    // one or two shards and plans no portability cell (scripts/lib/affected.ts).
    expect(prJobs(2, 0)).toBeLessThanOrEqual(14);
    // Every tidy shard and both portability cells: a build-config or graph-lite
    // change that reaches every source. detect and the aggregate run alone, so
    // the peak is two under the total.
    expect(prJobs(MAX_TIDY_SHARDS, PORTABILITY_RUNNERS.length)).toBeLessThanOrEqual(20);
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

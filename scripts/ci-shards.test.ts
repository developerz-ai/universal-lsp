import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { PORTABILITY_RUNNERS } from './lib/affected.ts';
import { parseShard } from './lib/asan-shards.ts';
import { REPO_ROOT } from './lib/git.ts';
import { MAX_TIDY_SHARDS } from './lib/tidy-scope.ts';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

/**
 * How CI splits the ASan + UBSan suite across jobs, how many jobs a run may take, and how big
 * each ccache may grow. Split from ci-parity.test.ts (one file, one job).
 * Sharding is only safe while the shards, together, still run every test: a
 * shard that drops tests reports green over tests that never ran, and nothing
 * errors. The ASan suite is split by test binary, and scripts/lib/asan-shards.test.ts
 * holds that plan.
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

// The gate's own test step: a run whose CPU records test-budget.ts reads (scripts/ctest.ts).
const DEV_TEST_COMMAND = 'CTEST_PARALLEL_LEVEL="$(nproc)" bun run scripts/ctest.ts --preset dev';
const ASAN_BUILD_COMMAND = 'bun run scripts/asan-shard.ts build "$SHARD"';
const ASAN_TEST_COMMAND =
  'CTEST_PARALLEL_LEVEL="$(nproc)" bun run scripts/asan-shard.ts test "$SHARD"';
const oneTo = (n: number) => Array.from({ length: n }, (_, i) => i + 1);

describe('the dev suite', () => {
  it('runs whole in one job per compiler', () => {
    // Every core of the runner, and no filter: a job that ran a part would need its other part.
    expect(Object.keys(build.strategy?.matrix ?? {})).toEqual(['compiler']);
    expect(build.strategy?.['fail-fast']).toBe(false);
    const test = build.steps.find((s) => s.name === 'Test');
    expect(test?.run).toBe(DEV_TEST_COMMAND);
    expect(test?.if).toBeUndefined();
    expect(build.name).toBe('Build + test ($' + '{{ matrix.compiler }})');
  });

  it('each compiler saves its ccache archive, and one cell the shared entries', () => {
    const saves = build.steps.filter((s) => s.uses?.startsWith('actions/cache/save@'));
    const of = (path: string) => saves.filter((s) => s.with?.path === path);
    expect(of('.cache/ccache')).toHaveLength(1);
    expect(of('.cache/ccache')[0]?.if).not.toContain('matrix.compiler');
    // The .debs and the dependency sources are one entry for every cell: two saving race.
    for (const save of saves.filter((s) => s.with?.path !== '.cache/ccache')) {
      expect(save.if).toContain(" && matrix.compiler == 'gcc'");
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
      if (job === jobs.fill) return sum; // After the merge only.
      const known = job === jobs.build ? ['compiler'] : ['shard'];
      expect(Object.keys(matrix).filter((key) => !known.includes(key))).toEqual([]);
      return sum + (Array.isArray(matrix.shard) ? matrix.shard.length : 1);
    }, 0);

  it('an ordinary PR run is 10 jobs at most, and the widest 16 of the 20 the org may run', () => {
    // The org's free plan runs 20 jobs at once across every PR and release. At 19
    // jobs of 10 minutes each another PR's CI sat pending until this one ended.
    // An ordinary change lints one or two shards and plans no portability cell
    // (scripts/lib/affected.ts).
    expect(prJobs(2, 0)).toBeLessThanOrEqual(10);
    // Every tidy shard and both portability cells: a build-config or graph-lite
    // change that reaches every source. detect and the aggregate run alone, so
    // the peak is two under the total.
    expect(prJobs(MAX_TIDY_SHARDS, PORTABILITY_RUNNERS.length)).toBeLessThanOrEqual(16);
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
      fill: 1000,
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

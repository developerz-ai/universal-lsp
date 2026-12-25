import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { planCi } from './lib/ci-plan.ts';
import { REPO_ROOT, trackedFiles } from './lib/git.ts';
import { MAX_TIDY_SHARDS } from './lib/tidy-scope.ts';
import { LANE_JOBS } from './suite-costs.ts';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

/**
 * How CI splits its suites across jobs, how many jobs a run may take, and how big each ccache
 * may grow. Split from ci-parity.test.ts (one file, one job). Sharding is only safe while the
 * shards, together, still run every test: a shard that drops tests reports green over tests
 * that never ran, and nothing errors. The suites are split by test binary, and
 * scripts/lib/suite-shards.test.ts holds that plan.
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

describe('a suite split across jobs', () => {
  it('is configured, built and tested whatever the shard, and one red shard cancels none', () => {
    for (const [id, tree] of [
      ['build', 'dev'],
      ['sanitizers', 'asan'],
    ] as const) {
      const job = jobs[id] as Job;
      expect(job.strategy?.['fail-fast']).toBe(false);
      const order = [
        job.steps.findIndex((s) => s.uses?.startsWith('oven-sh/setup-bun@')),
        job.steps.findIndex((s) => s.run === `cmake --preset ${tree}`),
        job.steps.findIndex((s) => s.run?.includes(`suite-shard.ts build ${tree} "$SHARD"`)),
        job.steps.findIndex((s) => s.run?.includes(`suite-shard.ts test ${tree} "$SHARD"`)),
      ];
      expect(order).not.toContain(-1);
      expect(order).toEqual([...order].sort((a, b) => a - b));
      for (const at of order) expect(job.steps[at]?.if).toBeUndefined();
    }
    expect(jobs.portability?.strategy?.['fail-fast']).toBe(false);
  });

  it('is named so that its measured times are found again', () => {
    // scripts/suite-costs.ts reads each lane's tests from the lines that start with its job.
    const names: Record<string, string> = {
      asan: jobs.sanitizers?.name ?? '',
      dev: (jobs.build?.name ?? '').replace('$' + '{{ matrix.compiler }}', 'clang'),
      macos: (jobs.portability?.name ?? '').replace('$' + '{{ matrix.runner }}', 'macos-15'),
      windows: (jobs.portability?.name ?? '').replace('$' + '{{ matrix.runner }}', 'windows-2025'),
    };
    for (const [lane, prefix] of Object.entries(LANE_JOBS))
      expect({ lane, starts: names[lane]?.startsWith(prefix) }).toEqual({ lane, starts: true });
  });

  it('refuses a shard whose suites did not register', async () => {
    // The driver lists the shard's tests first (listingProblems): a binary that
    // was not built, or a filter that selects nothing of a suite, is a red shard.
    const driver = await Bun.file(`${REPO_ROOT}/scripts/suite-shard.ts`).text();
    const check = driver.indexOf('listingProblems(listed, chosen.owns)');
    expect(check).toBeGreaterThan(-1);
    expect(check).toBeLessThan(
      driver.indexOf('return attach(shardArgv(tree, chosen).test, REPO_ROOT, fds);'),
    );
  });

  it('saves an archive only from a job that compiled every object of its tree', () => {
    const saves = (id: string) =>
      (jobs[id]?.steps ?? []).filter((s) => s.uses?.startsWith('actions/cache/save@'));
    const ccache = (id: string) => saves(id).filter((s) => s.with?.path === '.cache/ccache');
    // An ASan shard compiles a part: `fill` compiles the tree.
    expect(saves('sanitizers')).toEqual([]);
    expect(ccache('fill')).toHaveLength(1);
    // Main's dev suite is one job per compiler (ci-plan.test.ts), each with its own archive.
    expect(ccache('build')).toHaveLength(1);
    expect(ccache('build')[0]?.if).not.toContain('matrix.compiler');
    expect(ccache('portability')[0]?.if).toContain(" && matrix.suite == 'whole' && ");
    // The .debs and the dependency sources are one entry for every cell: two saving race.
    const shared = saves('build').filter((s) => s.with?.path !== '.cache/ccache');
    expect(shared).toHaveLength(2);
    for (const save of shared) expect(save.if).toContain(" && matrix.compiler == 'gcc'");
  });
});

describe('the job budget', () => {
  /** The jobs of a pull request's run, and how many run at once: detect and guards, then the lanes. */
  const prJobs = (changed: string[], reach: 'narrow' | 'wide', tidy: number) => {
    const { dev, asan, build, portability } = planCi({
      event: 'pull_request',
      changed,
      portable: changed,
      releaseOnly: false,
      proven: false,
      reach,
    });
    const lanes = dev.length + asan.length + Number(build) + portability.length + tidy;
    return { lanes, all: lanes + ['detect', 'guards', 'ci'].length };
  };

  it('an ordinary pull request is 10 jobs, and the widest leaves at least 2 of the 20 the org may run', () => {
    // Every job is one of these: a lane added to ci.yml is counted here too.
    expect(Object.keys(jobs).sort()).toEqual(
      ['detect', 'guards', 'build', 'sanitizers', 'release', 'portability', 'tidy', 'fill', 'ci'] //
        .sort(),
    );
    // The org's free plan runs 20 jobs at once, 5 of them on macOS, across every pull request
    // and release. An ordinary change lints one or two shards and brings no portability cell.
    const engine = ['engine/src/lsp/hierarchy.cpp'];
    expect(prJobs(engine, 'narrow', 1).all).toBeLessThanOrEqual(10);
    // A full tidy run now takes nine shards; the lane plan leaves room for all of them.
    expect(prJobs(engine, 'wide', MAX_TIDY_SHARDS).lanes).toBeLessThanOrEqual(17);
    // Everything to compile and lint again, on all three systems: a change of the build itself.
    // At 19 jobs of 10 minutes another pull request waited for the whole run: leave two slots.
    expect(prJobs(['CMakePresets.json'], 'wide', MAX_TIDY_SHARDS).lanes).toBeLessThanOrEqual(18);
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
      build: 800,
      fill: 2048,
      sanitizers: 2048,
      release: 2048,
      portability: 1200,
    };
    expect(ccacheJobs.map(([name]) => name).sort()).toEqual(Object.keys(floor).sort());
    for (const [name, job] of ccacheJobs) {
      expect(mib(job.env?.CCACHE_MAXSIZE ?? '')).toBeGreaterThanOrEqual(floor[name] as number);
    }
  });

  it('no ccache job takes its configuration from the cache directory', async () => {
    // `prefix_command` in <CCACHE_DIR>/ccache.conf runs before every compile, and that directory
    // holds what an earlier push handed over. ccache reads the file CCACHE_CONFIGPATH names
    // instead, and there is none: the workflow and cmake/BuildSpeed.cmake say it all.
    const root = '$' + '{{ github.workspace }}/';
    const tracked = await trackedFiles();
    for (const [name, job] of ccacheJobs) {
      const path = String(job.env?.CCACHE_CONFIGPATH ?? '');
      expect({ name, set: path.startsWith(root) }).toEqual({ name, set: true });
      expect(path).not.toStartWith(`${job.env?.CCACHE_DIR}/`);
      expect(tracked).not.toContain(path.slice(root.length));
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

import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { lanes, planCi, tidyMost } from './lib/ci-plan.ts';
import { REPO_ROOT, trackedFiles } from './lib/git.ts';
import { LANE_JOBS } from './suite-costs.ts';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

/**
 * How CI splits its suites across jobs, how many jobs a run may take, and what each ccache
 * holds. Split from ci-parity.test.ts (one file, one job). Sharding is only safe while the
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
        job.steps.findIndex((s) => s.run?.startsWith(`cmake --preset ${tree}`)),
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

  it('saves each archive from one job, which compiled what is in it', () => {
    const saves = (id: string) =>
      (jobs[id]?.steps ?? []).filter((s) => s.uses?.startsWith('actions/cache/save@'));
    const ccache = (id: string) => saves(id).filter((s) => s.with?.path === '.cache/ccache');
    // An ASan shard compiles a part: `fill` compiles the tree.
    expect(saves('sanitizers')).toEqual([]);
    expect(ccache('fill')).toHaveLength(1);
    // Main's gcc and Windows suites are two jobs each. The plan names an archive for each job, no
    // two the same (ci-plan.test.ts), and here it is that name which is restored and saved.
    const key = (name: string) =>
      '$' + `{{ runner.os }}-$` + `{{ matrix.${name} }}-$` + '{{ github.sha }}';
    for (const id of ['build', 'portability']) {
      const restores = (jobs[id]?.steps ?? []).filter(
        (s) => s.uses?.startsWith('actions/cache/restore@') && s.with?.path === '.cache/ccache',
      );
      expect(restores.map((s) => [s.id, s.if, s.with?.key])).toEqual([
        [undefined, "matrix.beside != ''", `ccache-${key('beside')}`],
        ['ccache', undefined, `ccache-${key('cache')}`],
      ]);
      expect(ccache(id)).toHaveLength(1);
      expect(ccache(id)[0]?.with?.key).toBe('$' + '{{ steps.ccache.outputs.cache-primary-key }}');
    }
    expect(ccache('portability')[0]?.if).toContain(" && matrix.suite == 'whole' && ");
    // The .debs and the dependency sources are one entry for every cell: two saving race.
    const shared = (id: string) => saves(id).filter((s) => s.with?.path !== '.cache/ccache');
    expect(shared('build')).toHaveLength(2);
    for (const save of shared('build'))
      expect(save.if).toContain(" && matrix.cache == 'dev-gcc-1'");
    expect(shared('portability')).toHaveLength(1);
    expect(shared('portability')[0]?.if).toContain(" && matrix.cache == 'dev-clang-1'");
  });
});

describe('the job budget', () => {
  /** The lanes of a pull request's run, with as many clang-tidy jobs as it asks for or gets. */
  const prLanes = (changed: string[], reach: 'narrow' | 'wide', tidy: number) => {
    const plan = planCi({
      event: 'pull_request',
      changed,
      portable: changed,
      releaseOnly: false,
      proven: false,
      reach,
    });
    return { lanes: lanes(plan) + Math.min(tidy, tidyMost(plan)), tidy: tidyMost(plan) };
  };

  it('an ordinary pull request is 8 lanes, and the widest leaves 2 of the 20 the org may run', () => {
    // Every job is one of these: a lane added to ci.yml is counted here too.
    const all = ['build', 'sanitizers', 'release', 'portability', 'tidy', 'fill'];
    // The last one runs on main alone. The others are over before a lane starts, or start after.
    const rest = ['detect', 'guards', 'scripts', 'ci', 'tidy-cache'];
    expect(Object.keys(jobs).sort()).toEqual([...all, ...rest].sort());
    // An ordinary change lints one or two shards and brings no portability cell.
    const engine = ['engine/src/lsp/hierarchy.cpp'];
    expect(prLanes(engine, 'narrow', 1).lanes).toBe(8);
    // Most of the engine to compile and lint again.
    expect(prLanes(engine, 'wide', 99)).toEqual({ lanes: 16, tidy: 8 });
    // On all three systems too: a change of the build itself.
    expect(prLanes(['CMakePresets.json'], 'wide', 99)).toEqual({ lanes: 18, tidy: 6 });
  });
});

describe('ccache size', () => {
  const ccacheJobs = Object.entries(jobs).filter(([, job]) => job.env?.CCACHE_DIR !== undefined);

  it('is never capped: a cap that the tree outgrows empties the cache, and says so to nobody', () => {
    // At 600M main restored its 770 MB of gcc objects and evicted each just before the build
    // asked for it: 1% hits and 17 to 23 minutes of compiling at every merge, for as long as the
    // logs go back, under a warning on each run's page. At 300M ASan had done the same.
    expect(ccacheJobs.map(([name]) => name).sort()).toEqual(
      ['build', 'fill', 'portability', 'release', 'sanitizers'].sort(),
    );
    for (const [name, job] of ccacheJobs)
      expect({ name, cap: job.env?.CCACHE_MAXSIZE }).toEqual({ name, cap: 0 });
  });

  it('is what one build used, in every archive main saves', () => {
    // Nothing else bounds them. Untrimmed, three generations filled the repository's 10 GB.
    for (const [name, job] of ccacheJobs) {
      const saves = job.steps.findIndex(
        (s) => s.uses?.startsWith('actions/cache/save@') && s.with?.path === '.cache/ccache',
      );
      if (saves === -1) continue;
      const trim = job.steps[saves - 1];
      expect({ name, trim: trim?.run }).toEqual({
        name,
        trim: 'ccache --evict-older-than "$(( $(date +%s) - STARTED ))s"',
      });
      expect(trim?.if).toBe(job.steps[saves]?.if as string);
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
});

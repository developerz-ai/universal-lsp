import { describe, expect, it } from 'bun:test';
import { PORTABILITY_RUNNERS } from './lib/affected.ts';
import { GATE_STEPS, type GateStep, stepCommand } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';
import { PINNED_CLANG_FORMAT, PINNED_CLANG_TIDY } from './lib/prereqs.ts';
import { selection, shardArgv } from './lib/suite-shards.ts';
import { TIDY_CACHE_DIR, TIDY_SHARD_EXPORT_DIR } from './lib/tidy-cache.ts';
import { tidyArgv } from './lib/tidy-scope.ts';

/**
 * Drift between the local gate and CI is invisible until it costs a day, so
 * assert it. A check that exists only in CI makes agents push red repeatedly and
 * blame the flake; a check that exists only locally means CI is not a gate.
 */
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const release = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();
const releaseBuild = await Bun.file(`${REPO_ROOT}/.github/workflows/release-build.yml`).text();
const toolchain = await Bun.file(`${REPO_ROOT}/docker/ci.Dockerfile`).text();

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
  'runs-on'?: string;
  needs?: string | string[];
  if?: string;
  'continue-on-error'?: boolean;
  steps: Step[];
  strategy?: { matrix: Record<string, unknown> };
}
interface Workflow {
  env?: Record<string, string>;
  jobs: Record<string, Job>;
}
const jobsOf = (yaml: string) => (Bun.YAML.parse(yaml) as Workflow).jobs;
/** A job that calls a workflow has no steps of its own. */
const stepsOf = (yaml: string) => Object.values(jobsOf(yaml)).flatMap((job) => job.steps ?? []);
const ciJobs = jobsOf(ci);
const ciSteps = stepsOf(ci);
/** Every workflow, discovered: a new file is held to the pins without being listed. */
const workflowFiles = [...new Bun.Glob('*.yml').scanSync(`${REPO_ROOT}/.github/workflows`)].sort();
/** The repository's own actions: steps of the jobs that use them, and held to the same. */
const ownActions = [
  ...new Bun.Glob('*/action.yml').scanSync(`${REPO_ROOT}/.github/actions`),
].sort();
const actionSteps = await Promise.all(
  ownActions.map(async (file) => {
    const text = await Bun.file(`${REPO_ROOT}/.github/actions/${file}`).text();
    return (Bun.YAML.parse(text) as { runs: { steps: Step[] } }).runs.steps;
  }),
);
const allSteps = [
  ...(
    await Promise.all(
      workflowFiles.map((file) => Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text()),
    )
  ).flatMap(stepsOf),
  ...actionSteps.flat(),
];
/** The tidy job's clang-tidy step: the driver `bin/dev tidy` runs too. */
const TIDY_COMMAND = 'bun run scripts/tidy.ts "$TIDY_SCOPE" --shard "$SHARD" --enforced';
/** The detect job's step that sizes the tidy job's matrix. */
const TIDY_PLAN_COMMAND = 'bun run scripts/tidy.ts "$TIDY_SCOPE" --plan';
const TIDY_SCOPE = '$' + "{{ github.event_name == 'pull_request' && '--changed' || '--all' }}";
/**
 * Gate steps CI runs through the shard driver, which appends a shard's targets or
 * test filter to the gate's own argv (scripts/lib/suite-shards.ts), and the job.
 */
const DRIVER = 'bun run scripts/suite-shard.ts';
const SHARDED: Record<string, [job: string, command: string]> = {
  build: ['build', `${DRIVER} build dev "$SHARD"`],
  test: ['build', `${DRIVER} test dev "$SHARD"`],
  'asan-build': ['sanitizers', `${DRIVER} build asan "$SHARD"`],
  'asan-test': ['sanitizers', `${DRIVER} test asan "$SHARD"`],
};

/** Gate steps CI runs in another form, and the line of that form. */
const OTHER_FORM: Record<string, [file: string, line: string]> = {
  // The same driver and checks, split into shards.
  tidy: ['ci.yml', TIDY_COMMAND],
  // The gate itself, against the runner's own pins; here it can only be estimated.
  micro: ['micro.yml', 'bun run scripts/perf/micro.ts --bench '],
};

describe('CI parity', () => {
  it('a gate step CI runs in another form is run there, and names the tool it needs here', async () => {
    for (const [id, [file, line]] of Object.entries(OTHER_FORM)) {
      const yaml = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
      const gate = GATE_STEPS.find((s) => s.id === id);
      expect({ id, ci: yaml.includes(line), tool: gate?.tool !== undefined }).toEqual({
        id,
        ci: true,
        tool: true,
      });
    }
    // A step CI runs as written may name a tool too: then it is not run here without it.
    const named = GATE_STEPS.filter((s) => s.tool !== undefined && !ci.includes(stepCommand(s)));
    expect(named.map((s) => s.id)).toEqual(Object.keys(OTHER_FORM));
  });

  it('graph-lite -O3 is built by GCC whatever CXX says, and is not run here without it', () => {
    const step = GATE_STEPS.find((s) => s.id === 'optimised');
    expect(step?.argv).toContain('-DCMAKE_CXX_COMPILER=g++');
    expect(step?.tool?.bin).toBe('g++');
    expect(ci).toContain(stepCommand(step as GateStep));
  });

  it('CI runs every local gate command, starting with the frozen dependency install', () => {
    expect(GATE_STEPS[0]?.argv.join(' ')).toBe('bun install --frozen-lockfile');
    const missing = GATE_STEPS.filter(
      (s) => !(s.id in SHARDED || s.id in OTHER_FORM) && !ci.includes(stepCommand(s)),
    );
    expect(missing.map(stepCommand)).toEqual([]);
  });

  it('CI builds and runs both suites through the shard driver, which runs the gate argv', () => {
    // The commands are not in ci.yml as text: a shard builds and runs a part of them. So hold
    // both ends: the job runs the driver, unconditionally, and the driver's commands for the
    // one-shard plan are the gate's, word for word.
    for (const [id, [job, command]] of Object.entries(SHARDED)) {
      const step = ciJobs[job]?.steps.find((s) => s.run === command);
      expect({ id, found: step !== undefined, if: step?.if }).toEqual({ id, found: true });
      expect(ciJobs[job]?.env?.SHARD).toBe('$' + '{{ matrix.shard }}');
    }
    const gate = (id: string) => GATE_STEPS.find((s) => s.id === id)?.argv;
    expect(Object.keys(SHARDED).map(gate)).not.toContain(undefined);
    const whole = selection([['a_test']], { index: 1, total: 1 });
    expect(shardArgv('dev', whole)).toEqual({
      build: gate('build') as string[],
      test: gate('test') as string[],
    });
    expect(shardArgv('asan', whole)).toEqual({
      build: gate('asan-build') as string[],
      test: gate('asan-test') as string[],
    });
    for (const [job, preset] of [
      ['build', 'dev'],
      ['sanitizers', 'asan'],
    ] as const) {
      const steps = ciJobs[job]?.steps ?? [];
      const configure = steps.findIndex((s) => s.run?.startsWith(`cmake --preset ${preset}`));
      expect(configure).toBeGreaterThan(-1);
      expect(configure).toBeLessThan(steps.findIndex((s) => s.name === 'Build'));
    }
  });

  it('CI pins runners deliberately', () => {
    // Changing where CI runs means changing this assertion in the same commit,
    // with a human deciding. A "temporary" runner switch nobody reverses is how
    // a repo's required check goes absent rather than red.
    const runners = [...ci.matchAll(/runs-on:\s*(\S+)/g)].map((m) => m[1]);
    expect(runners.length).toBeGreaterThan(0);
    expect([...new Set(runners)]).toEqual(['ubuntu-latest', '$' + '{{']);
    // The portability matrix uses the release's own macOS and Windows labels
    // (release-build.yml `native`), so a label change is made in both.
    const offLinux = Object.entries(ciJobs).filter(([, job]) => job['runs-on'] !== 'ubuntu-latest');
    expect(offLinux.map(([id]) => id)).toEqual(['portability']);
    expect(ciJobs.portability?.['runs-on']).toBe('$' + '{{ matrix.runner }}');
    // Which labels those are is the plan's (scripts/lib/ci-plan.ts).
    expect(PORTABILITY_RUNNERS).toEqual(['macos-15', 'windows-2025']);
    const cells = (jobsOf(releaseBuild).native?.strategy?.matrix.include ?? []) as Array<{
      runner: string;
    }>;
    const releaseRunners = cells.map((cell) => cell.runner);
    for (const runner of PORTABILITY_RUNNERS) expect(releaseRunners).toContain(runner);
  });

  it('every CI job carries a timeout — a hung job holds the merge and teaches nothing', () => {
    // Scan the jobs block only: `on:` also has two-space keys, and counting
    // those made this assertion pass or fail for the wrong reason.
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const timeouts = [...jobsBlock.matchAll(/^ {4}timeout-minutes:/gm)];

    expect(jobs.length).toBeGreaterThan(0);
    expect(timeouts.length).toBe(jobs.length);
  });

  it('the aggregate job needs every other job, so a new job cannot be forgotten', () => {
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const needed = [ciJobs.ci?.needs ?? []].flat();

    // Every job except the aggregate itself must be in its needs list, but the two that
    // save main's caches: no verdict on the commit, so the required check never waits for them.
    const caches = ['fill', 'tidy-cache'];
    const noVerdict = ['ci', ...caches];
    expect(jobs.filter((j) => !noVerdict.includes(j) && !needed.includes(j))).toEqual([]);
    for (const id of caches)
      expect({ id, may: ciJobs[id]?.['continue-on-error'] }).toEqual({ id, may: true });
  });

  it('caches are restored on every run and saved only by a push to main', () => {
    // A PR that saves fills the cache quota with entries no other branch can read,
    // and evicts the main entries every branch restores from.
    // The combined action saves in its post step, on every event — never use it.
    expect(ciSteps.filter((s) => s.uses?.startsWith('actions/cache@'))).toEqual([]);

    const saves = ciSteps.filter((s) => s.uses?.startsWith('actions/cache/save@'));
    expect(saves.length).toBeGreaterThan(0);
    for (const job of Object.values(ciJobs))
      for (const save of job.steps.filter((s) => saves.includes(s))) {
        // BOTH, joined by &&: `push || main` would let a manual run on main save. Of the job, or
        // of the step.
        const when = [job.if ?? '', save.if ?? ''];
        const onMain = "github.event_name == 'push' && github.ref == 'refs/heads/main'";
        expect(when.some((text) => text === onMain || text.startsWith(`${onMain} && `))).toBe(true);
        expect(when.join()).not.toContain('||');
      }

    const restored = ciSteps
      .filter((s) => s.uses?.startsWith('actions/cache/restore@'))
      .map((s) => s.with?.path);
    expect(saves.map((s) => s.with?.path).filter((path) => !restored.includes(path))).toEqual([]);
  });

  it('a ccache archive is saved only when the build added something to it', () => {
    // The key carries the SHA, so without this every push to main uploads three
    // archives identical to the ones it restored.
    const saves = ciSteps.filter(
      (s) => s.uses?.startsWith('actions/cache/save@') && s.with?.path === '.cache/ccache',
    );
    expect(saves.length).toBeGreaterThan(0);
    for (const save of saves) {
      expect(save.if).toEndWith(" && steps.ccache-stats.outputs.misses != '0'");
    }
    // The counters come back with the restored archive: unless they are zeroed
    // first, "misses" counts every earlier run and is never 0.
    // And zeroed BEFORE the build: after it, the reset erases the very misses
    // that decide the save. So the order is asserted per job, not the count.
    const ccache = (s: Step, action: string) =>
      s.uses?.startsWith(`actions/cache/${action}@`) && s.with?.path === '.cache/ccache';
    const jobs = Object.values(ciJobs).filter((job) => job.steps.some((s) => ccache(s, 'save')));
    expect(jobs.length).toBe(saves.length);
    for (const { steps } of jobs) {
      const order = [
        steps.findIndex((s) => ccache(s, 'restore')),
        steps.findIndex((s) => s.run?.startsWith('ccache --zero-stats && ') ?? false),
        steps.findIndex((s) => s.name === 'Build'),
        steps.findIndex((s) => s.id === 'ccache-stats'),
        // Only what this build used is saved: three archives that each kept every older
        // build's objects filled the repository's 10 GB.
        steps.findIndex((s) => s.run?.startsWith('ccache --evict-older-than ') ?? false),
        steps.findIndex((s) => ccache(s, 'save')),
      ];
      expect(order).not.toContain(-1);
      expect(order).toEqual([...order].sort((a, b) => a - b));
    }
  });

  it('the aggregate job fails closed when detect did not succeed', async () => {
    // Every build lane is gated on detect's output. A detect that is skipped
    // leaves them skipped too: no "failure" to find, and a green required check.
    const grade = ciJobs.ci?.steps.find((s) => s.name === 'Grade the run');
    expect(grade?.env?.DETECT_RESULT).toBe('$' + '{{ needs.detect.result }}');
    expect(grade?.env?.NEEDS).toBe('$' + '{{ toJSON(needs) }}');

    // Run the grading script itself: asserting on its text passes just as well
    // when the branch it guards says `exit 0`.
    const exitCode = (detect: string, results: Record<string, string>) => {
      const needs = Object.fromEntries(
        Object.entries({ detect, ...results }).map(([job, result]) => [job, { result }]),
      );
      return Bun.spawn(['bash', '-c', grade?.run ?? 'exit 99'], {
        env: {
          PATH: process.env.PATH,
          DETECT_RESULT: detect,
          NEEDS: JSON.stringify(needs, null, 2),
        },
        stdout: 'ignore',
        stderr: 'ignore',
      }).exited;
    };
    const green = { guards: 'success', build: 'success', sanitizers: 'success' };

    expect(await exitCode('success', green)).toBe(0);
    // A docs-only change: detect succeeded and chose to skip the build lanes.
    expect(await exitCode('success', { guards: 'success', build: 'skipped' })).toBe(0);
    for (const detect of ['failure', 'skipped', 'cancelled']) {
      expect(await exitCode(detect, { guards: 'success', build: 'skipped' })).toBe(1);
    }
    expect(await exitCode('success', { ...green, build: 'failure' })).toBe(1);
    expect(await exitCode('success', { ...green, sanitizers: 'cancelled' })).toBe(1);
  });

  it('every action is pinned to a commit SHA, in every workflow', () => {
    for (const file of ['ci.yml', 'release.yml', 'release-please.yml', 'pr-title.yml']) {
      expect(workflowFiles).toContain(file);
    }
    // A tag is mutable: `@v7` runs whatever that tag points at on the day.
    const unpinned = allSteps
      .map((s) => s.uses)
      .filter((u): u is string => u !== undefined && !/@[0-9a-f]{40}$/.test(u))
      .filter((u) => !ownActions.includes(`${u.replace('./.github/actions/', '')}/action.yml`));
    expect(unpinned).toEqual([]);
  });

  it('clang-format and clang-tidy are installed and run by pinned major, in every workflow', () => {
    // Their verdicts change between releases: a new clang-tidy promotes a check
    // to an error, a new clang-format reflows. Unversioned, the runner image
    // decides what "clean" means and the gate goes red on an upgrade nobody made.
    const runs = allSteps.map((s) => s.run ?? '');
    for (const [tool, pinned] of [
      ['clang-format', PINNED_CLANG_FORMAT],
      ['clang-tidy', PINNED_CLANG_TIDY],
    ] as const) {
      // Every mention is the pinned binary — the one the local tooling names too.
      expect(runs.filter((run) => run.replaceAll(pinned, '').includes(tool))).toEqual([]);
    }

    // Each job that runs one installs it itself: another job's install is another runner's.
    const releaseJobs = jobsOf(release);
    for (const [job, pinned] of [
      [ciJobs.guards, PINNED_CLANG_FORMAT],
      [ciJobs.tidy, PINNED_CLANG_TIDY],
    ] as const) {
      const install = new RegExp(`^scripts/ci/apt-install\\.sh .*${pinned}\\b`);
      expect(job?.steps.some((s) => install.test(s.run ?? ''))).toBe(true);
    }

    // And runs it: an install beside a deleted, commented-out or `if: false`
    // command pins nothing. So only the lines of unconditional steps count.
    const commands = (job?: Job) =>
      (job?.steps ?? [])
        .filter((s) => s.if === undefined)
        .flatMap((s) => (s.run ?? '').split('\n').map((line) => line.trim()));
    // clang-tidy runs through the driver, which names the pinned binary itself.
    expect(commands(ciJobs.tidy)).toContain(TIDY_COMMAND);
    expect(tidyArgv('x.cpp', [])[0]).toBe(PINNED_CLANG_TIDY);
    const format = ciJobs.guards?.steps.find((s) => s.run === 'bun run scripts/format.ts --check');
    expect(format?.env?.CLANG_FORMAT).toBe(PINNED_CLANG_FORMAT);
    expect(format?.if).toBeUndefined();
    // A release does not re-run the gate: it requires CI's verdict on the tagged commit.
    expect(commands(releaseJobs.verify)).toContain(
      'bun run scripts/release/ci-passed.ts --sha "$SHA" --timeout-min 60',
    );
  });

  it('the guards job and toolchain image install llvm-18 for the Linux symbolization tests', () => {
    const steps = ciJobs.guards?.steps ?? [];
    const install = steps.findIndex((s) => {
      const args = s.run?.match(/^scripts\/ci\/apt-install\.sh "[^"\n]+" ([\w -]+)$/)?.[1];
      return s.if === undefined && args?.split(/\s+/).includes('llvm-18');
    });
    const tests = steps.findIndex(
      (s) => s.if === undefined && s.run?.startsWith('bun run scripts/script-tests.ts scripts/ '),
    );
    expect(install).toBeGreaterThanOrEqual(0);
    expect(install).toBeLessThan(tests);

    const instructions = toolchain.replace(/^\s*#.*$/gm, '').replace(/\\\r?\n/g, ' ');
    const packages = /^RUN apt-get update\s+&& apt-get install ([^&;\n]+)/m.exec(instructions)?.[1];
    expect(packages?.trim().split(/\s+/)).toContain('llvm-18');
  });

  it('clang-tidy runs in parallel: scoped to the diff on a PR, everything otherwise', async () => {
    // Sequential over every source it took 10-13 minutes and timed out a PR.
    const steps = ciJobs.tidy?.steps ?? [];
    const index = (pred: (s: Step) => boolean) => steps.findIndex(pred);
    const tidy = steps.find((s) => s.run === TIDY_COMMAND);

    // A PR lints what its diff reaches; main, the merge queue and a manual run
    // lint everything. The fallback is `--all`, so a new trigger gets the full run.
    expect(tidy?.env?.TIDY_SCOPE).toBe(TIDY_SCOPE);
    expect(tidy?.env?.BASE_REF).toBe(
      '$' +
        "{{ github.event_name == 'pull_request' && format('origin/{0}', github.base_ref) || '' }}",
    );

    // The scope is a diff against the base branch: without the history and the
    // base ref it cannot be computed, and tidy-scope widens to everything — a
    // correct result that silently gives the speed back.
    const checkout = steps.find((s) => s.uses?.startsWith('actions/checkout@'));
    expect(checkout?.with?.['fetch-depth']).toBe(0);
    const order = [
      index((s) => s === checkout),
      index((s) => s.name === 'Fetch the PR base branch'),
      index((s) => s.uses?.startsWith('oven-sh/setup-bun@') ?? false),
      index((s) => s.name === 'Configure (for compile_commands.json)'),
      index((s) => s === tidy),
    ];
    expect(order).not.toContain(-1);
    expect(order).toEqual([...order].sort((a, b) => a - b));
    expect(steps[order[1] as number]?.if).toBe("github.event_name == 'pull_request'");

    // Nothing invokes the binary directly: that is the one-process, one-core run.
    const direct = ciSteps
      .flatMap((s) => (s.run ?? '').split('\n'))
      .filter((line) => /^\s*(run-)?clang-tidy/.test(line));
    expect(direct).toEqual([]);

    // And the driver is the parallel one: memory-sized workers unless told otherwise.
    const driver = await Bun.file(`${REPO_ROOT}/scripts/tidy.ts`).text();
    expect(driver).toContain('parseTidyArgs(process.argv.slice(2), planWorkers().aux)');
    expect(driver).toContain('await runPool(files, jobs, ');
  });

  it('a full clang-tidy run is split across shards that detect plans', async () => {
    // One job over every source took 31-43 minutes and overran its timeout.
    const plan = ciJobs.detect?.steps.find((s) => s.run === TIDY_PLAN_COMMAND);
    const tidy = ciJobs.tidy?.steps.find((s) => s.run === TIDY_COMMAND);
    // Plan and shards must compute one selection: same scope, same base. On a PR
    // detect's job-level BASE_REF is the base branch, as the shard's is.
    expect(plan?.id).toBe('tidy');
    const told = (output: string) => '$' + `{{ steps.detect.outputs.${output} }}`;
    expect(plan?.env).toEqual({
      TIDY_SCOPE: told('tidy_scope'),
      TIDY_MOST: told('tidy_most'),
      TIDY_MOST_NARROW: told('tidy_most_narrow'),
    });
    expect(plan?.if).toBe("steps.detect.outputs.tidy_scope != ''");
    // The shards split by the plan's own list of what is left to lint: one that worked it out
    // again could split another way, and a file would be in no shard.
    expect(tidy?.env?.TIDY_STALE).toBe('$' + '{{ needs.detect.outputs.tidy_stale }}');
    expect(tidy?.env?.SHARD).toBe('$' + '{{ matrix.shard }}');

    const shards = '$' + '{{ fromJSON(needs.detect.outputs.tidy_shards) }}';
    expect(ciJobs.tidy?.strategy?.matrix.shard).toBe(shards);
    // An empty matrix fails the workflow; a change that reaches no source skips the job.
    expect(ciJobs.tidy?.if).toBe("needs.detect.outputs.tidy_shards != '[]'");
    expect(ci).toContain('tidy_shards: $' + "{{ steps.tidy.outputs.tidy_shards || '[]' }}");

    // The aggregate grades the shards: its first grade reads a skipped job as
    // fine, which is green over a matrix that never ran.
    const job = ciJobs.ci;
    expect(job?.if).toBe('always()');
    expect([job?.needs].flat()).toContain('tidy');
    const grade = job?.steps.find((s) => s.name === 'Grade the clang-tidy shards');
    expect(grade?.env).toEqual({
      TIDY_RESULT: '$' + '{{ needs.tidy.result }}',
      TIDY_SHARDS: '$' + '{{ needs.detect.outputs.tidy_shards }}',
    });
    const exitCode = (result: string, planned: string) =>
      Bun.spawn(['bash', '-c', grade?.run ?? 'exit 99'], {
        env: { PATH: process.env.PATH, TIDY_RESULT: result, TIDY_SHARDS: planned },
        stdout: 'ignore',
        stderr: 'ignore',
      }).exited;
    expect(await exitCode('success', '["1/4","2/4","3/4","4/4"]')).toBe(0);
    expect(await exitCode('skipped', '[]')).toBe(0);
    for (const result of ['failure', 'cancelled', 'skipped']) {
      expect(await exitCode(result, '["1/1"]')).toBe(1);
    }
    // detect failed: no plan at all, and the shards were skipped with it.
    expect(await exitCode('skipped', '')).toBe(1);
    // The last grade and `always()`: a red job above must not hide the shards' verdict.
    const names = job?.steps.map((s) => s.name).filter((name) => name?.startsWith('Grade '));
    expect(names?.at(-1)).toBe(grade?.name);
    expect(grade?.if).toBe('always()');
    // actionlint is a whole-tree guard: it runs, unconditionally, in that lane.
    expect(ciJobs.guards?.steps.find((s) => s.name === 'actionlint')?.if).toBeUndefined();
    expect(ciJobs.guards?.steps.some((s) => s.name === 'actionlint')).toBe(true);
  });

  it('clang-tidy replays unchanged files from a cache that main alone saves, whole', () => {
    // scripts/lib/tidy-cache.ts keys each entry on every byte clang-tidy read.
    const steps = ciJobs.tidy?.steps ?? [];
    const dir = TIDY_CACHE_DIR;
    const isCache = (s: Step, action: string) =>
      (s.uses?.startsWith(`actions/cache/${action}@`) ?? false) && s.with?.path === dir;
    const restore = steps.findIndex((s) => isCache(s, 'restore'));
    const tidy = steps.findIndex((s) => s.run === TIDY_COMMAND);
    expect(restore).toBeGreaterThanOrEqual(0);
    expect(restore).toBeLessThan(tidy);
    expect(steps[restore]?.with?.['restore-keys']).toBe('tidy-$' + '{{ runner.os }}-');

    // A shard keeps only its own files' entries; `tidy-cache` merges them. A shard
    // that saved by itself would publish a cache holding a sixth of the files.
    expect(steps.filter((s) => isCache(s, 'save'))).toEqual([]);
    const upload = steps.find((s) => s.with?.name === 'tidy-cache-$' + '{{ strategy.job-index }}');
    expect(upload?.if).toBe("github.event_name == 'push' && github.ref == 'refs/heads/main'");
    // The shard's export, never the cache it pruned nothing from (tidy.ts --shard).
    expect(upload?.with?.path).toBe(TIDY_SHARD_EXPORT_DIR);
    expect(steps.indexOf(upload as Step)).toBeGreaterThan(tidy);

    // Once every shard was clean, and no later: for as long as another lane of main ran, each
    // run that started linted again what this one had.
    const saver = ciJobs['tidy-cache'];
    expect(saver?.needs).toBe('tidy');
    expect(saver?.if).toBe("github.event_name == 'push' && github.ref == 'refs/heads/main'");
    const [download, save] = saver?.steps ?? [];
    expect(download?.uses).toStartWith('actions/download-artifact@');
    expect(download?.with).toEqual({ pattern: 'tidy-cache-*', path: dir, 'merge-multiple': true });
    expect(isCache(save as Step, 'save')).toBe(true);
    expect(save?.with?.key).toBe(steps[restore]?.with?.key);
  });

  it('no checkout leaves the token in the git config', () => {
    const checkouts = allSteps.filter((s) => s.uses?.startsWith('actions/checkout@'));
    expect(checkouts.length).toBeGreaterThan(0);
    expect(checkouts.filter((s) => s.with?.['persist-credentials'] !== false)).toEqual([]);
  });

  it('CI also runs for the merge queue and on demand', () => {
    const triggers = ci.slice(ci.indexOf('\non:\n'), ci.indexOf('\npermissions:\n'));
    for (const trigger of ['pull_request', 'push', 'merge_group', 'workflow_dispatch']) {
      expect(triggers).toMatch(new RegExp(`^ {2}${trigger}:`, 'm'));
    }
  });
});

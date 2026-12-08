import { describe, expect, it } from 'bun:test';

import { GATE_STEPS, stepCommand } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';
import { PINNED_CLANG_FORMAT, PINNED_CLANG_TIDY } from './lib/prereqs.ts';
import { tidyArgv } from './lib/tidy-scope.ts';

/**
 * Drift between the local gate and CI is invisible until it costs a day, so
 * assert it. A check that exists only in CI makes agents push red repeatedly and
 * blame the flake; a check that exists only locally means CI is not a gate.
 */
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const release = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();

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
  steps: Step[];
  strategy?: { matrix: Record<string, unknown> };
}
interface Workflow {
  env?: Record<string, string>;
  jobs: Record<string, Job>;
}
const jobsOf = (yaml: string) => (Bun.YAML.parse(yaml) as Workflow).jobs;
const stepsOf = (yaml: string) => Object.values(jobsOf(yaml)).flatMap((job) => job.steps);
const ciJobs = jobsOf(ci);
const ciSteps = stepsOf(ci);
const allSteps = [...ciSteps, ...stepsOf(release)];
/** The static job's clang-tidy step: the driver `bin/dev tidy` runs too. */
const TIDY_COMMAND = 'bun run scripts/tidy.ts "$TIDY_SCOPE"';

const CPM_PATH = '$' + '{{ env.CPM_SOURCE_CACHE }}';

/**
 * What is wrong with how `jobs` use the third-party dependency cache
 * (cmake/ThirdParty.cmake fetches every pinned archive at configure time into
 * CPM_SOURCE_CACHE). Reads the parsed steps, not the text: a rule matched by
 * regex is passed by any step spelled a little differently.
 */
function dependencyCacheProblems(
  env: Record<string, string> | undefined,
  jobs: Record<string, Job>,
): string[] {
  const problems: string[] = [];
  if (!env?.CPM_SOURCE_CACHE) problems.push('no workflow-level CPM_SOURCE_CACHE');
  for (const [job, { steps }] of Object.entries(jobs)) {
    // A job that configures without the cache re-downloads every archive on every
    // run, and so does one that restores it after the step that needed it.
    const consumer = steps.findIndex((s) => /cmake --preset|bin\/check/.test(s.run ?? ''));
    if (consumer < 0) continue;
    const restore = steps.findIndex(
      (s) => s.uses?.startsWith('actions/cache/restore@') && s.with?.path === CPM_PATH,
    );
    if (restore < 0) {
      problems.push(`${job}: configures without restoring the dependency cache`);
      continue;
    }
    if (restore > consumer) {
      problems.push(`${job}: restores the dependency cache after the step that configures`);
    }
    const inputs = steps[restore]?.with ?? {};
    // A key that ignores the manifest serves a cache from before a re-pin.
    if (!String(inputs.key ?? '').includes("hashFiles('third_party/manifest.json'")) {
      problems.push(`${job}: the cache key does not hash third_party/manifest.json`);
    }
    // A prefix restore brings back the previous pins' sources, and the save then
    // stores both: every re-pin grows the entry every later job downloads.
    if ('restore-keys' in inputs) {
      problems.push(`${job}: restore-keys carries superseded pins into the next save`);
    }
  }
  return problems;
}

/** One job around `steps`, for the rule's own tests. */
const jobWith = (...steps: Step[]): Record<string, Job> => ({ build: { steps } });
const CPM_ENV = { CPM_SOURCE_CACHE: '~/.cache/CPM' };
const RESTORE: Step = {
  uses: 'actions/cache/restore@v6',
  with: { path: CPM_PATH, key: 'cpm-$' + "{{ hashFiles('third_party/manifest.json') }}" },
};
const CONFIGURE: Step = { name: 'Configure', run: 'cmake --preset dev' };

describe('CI parity', () => {
  it('CI runs every command bin/check runs', () => {
    const missing = GATE_STEPS.filter((s) => !ci.includes(stepCommand(s))).map(stepCommand);
    expect(missing).toEqual([]);
  });

  it('CI pins runners deliberately', () => {
    // Changing where CI runs means changing this assertion in the same commit,
    // with a human deciding. A "temporary" runner switch nobody reverses is how
    // a repo's required check goes absent rather than red.
    const runners = [...ci.matchAll(/runs-on:\s*(\S+)/g)].map((m) => m[1]);
    expect(runners.length).toBeGreaterThan(0);
    expect([...new Set(runners)]).toEqual(['ubuntu-latest']);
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
    const aggregate = jobsBlock.match(/^ {4}needs: \[([^\]]+)\]/m)?.[1] ?? '';
    const needed = aggregate.split(',').map((s) => s.trim());

    // Every job except the aggregate itself must be in its needs list.
    expect(jobs.filter((j) => j !== 'ci' && !needed.includes(j))).toEqual([]);
  });

  it('caches are restored on every run and saved only by a push to main', () => {
    // A PR that saves fills the cache quota with entries no other branch can read,
    // and evicts the main entries every branch restores from.
    // The combined action saves in its post step, on every event — never use it.
    expect(ciSteps.filter((s) => s.uses?.startsWith('actions/cache@'))).toEqual([]);

    const saves = ciSteps.filter((s) => s.uses?.startsWith('actions/cache/save@'));
    expect(saves.length).toBeGreaterThan(0);
    for (const save of saves) {
      // BOTH, joined by &&: `push || main` would let a manual run on main save.
      expect(save.if).toStartWith(
        "github.event_name == 'push' && github.ref == 'refs/heads/main' && ",
      );
      expect(save.if).not.toContain('||');
    }

    const restored = ciSteps
      .filter((s) => s.uses?.startsWith('actions/cache/restore@'))
      .map((s) => s.with?.path);
    expect(saves.map((s) => s.with?.path).filter((path) => !restored.includes(path))).toEqual([]);
  });

  it('every job that configures restores the dependency cache first, by exact key', () => {
    const workflow = Bun.YAML.parse(ci) as Workflow;
    expect(dependencyCacheProblems(workflow.env, workflow.jobs)).toEqual([]);
    // release.yml: the tag's full gate on Linux. The macOS and Windows cells would
    // never hit (only ubuntu writes the entry), so they just download.
    const tagged = Bun.YAML.parse(release) as Workflow;
    expect(dependencyCacheProblems(tagged.env, { verify: tagged.jobs.verify as Job })).toEqual([]);
    // Somebody has to write it, and only from main (the rule above).
    const save = ciSteps.find(
      (s) => s.uses?.startsWith('actions/cache/save@') && s.with?.path === CPM_PATH,
    );
    expect(save).toBeDefined();
  });

  describe('the dependency cache rule', () => {
    it('accepts a restore before the configure', () => {
      expect(dependencyCacheProblems(CPM_ENV, jobWith(RESTORE, CONFIGURE))).toEqual([]);
    });

    it('rejects a workflow with no CPM_SOURCE_CACHE', () => {
      expect(dependencyCacheProblems({}, jobWith(RESTORE, CONFIGURE))).toEqual([
        'no workflow-level CPM_SOURCE_CACHE',
      ]);
    });

    it('rejects a job that configures with no restore', () => {
      expect(dependencyCacheProblems(CPM_ENV, jobWith(CONFIGURE))).toEqual([
        'build: configures without restoring the dependency cache',
      ]);
    });

    it('rejects a restore placed after the configure step', () => {
      expect(dependencyCacheProblems(CPM_ENV, jobWith(CONFIGURE, RESTORE))).toEqual([
        'build: restores the dependency cache after the step that configures',
      ]);
    });

    it('rejects restore-keys, which would carry superseded pins into the next save', () => {
      const prefix = { ...RESTORE, with: { ...RESTORE.with, 'restore-keys': 'cpm-' } };
      expect(dependencyCacheProblems(CPM_ENV, jobWith(prefix, CONFIGURE))).toEqual([
        'build: restore-keys carries superseded pins into the next save',
      ]);
    });

    it('rejects a key that ignores the manifest', () => {
      const stale = { ...RESTORE, with: { ...RESTORE.with, key: 'cpm-linux' } };
      expect(dependencyCacheProblems(CPM_ENV, jobWith(stale, CONFIGURE))).toEqual([
        'build: the cache key does not hash third_party/manifest.json',
      ]);
    });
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
        steps.findIndex((s) => s.run === 'ccache --zero-stats'),
        steps.findIndex((s) => s.name === 'Build'),
        steps.findIndex((s) => s.id === 'ccache-stats'),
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

  it('a PR builds with clang; the merge queue, main and a manual run add gcc', () => {
    // Anything that is not a pull_request gets both cells — the merge queue above
    // all: it is the last point a gcc-only break can be stopped before main.
    expect(ciJobs.build?.strategy?.matrix.compiler).toBe(
      '$' +
        `{{ fromJSON(github.event_name == 'pull_request' && '["clang"]' || '["clang", "gcc"]') }}`,
    );
  });

  it('every action is pinned to a commit SHA, in every workflow', () => {
    // A tag is mutable: `@v7` runs whatever that tag points at on the day.
    const unpinned = allSteps
      .map((s) => s.uses)
      .filter((u): u is string => u !== undefined && !/@[0-9a-f]{40}$/.test(u));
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
      [ciJobs.static, PINNED_CLANG_TIDY],
      [releaseJobs.verify, PINNED_CLANG_FORMAT],
    ] as const) {
      const install = new RegExp(`apt-get install .*${pinned}\\b`);
      expect(job?.steps.some((s) => install.test(s.run ?? ''))).toBe(true);
    }

    // And runs it: an install beside a deleted, commented-out or `if: false`
    // command pins nothing. So only the lines of unconditional steps count.
    const commands = (job?: Job) =>
      (job?.steps ?? [])
        .filter((s) => s.if === undefined)
        .flatMap((s) => (s.run ?? '').split('\n').map((line) => line.trim()));
    // clang-tidy runs through the driver, which names the pinned binary itself.
    expect(commands(ciJobs.static)).toContain(TIDY_COMMAND);
    expect(tidyArgv('x.cpp', [])[0]).toBe(PINNED_CLANG_TIDY);
    const format = ciJobs.guards?.steps.find((s) => s.run === 'bun run scripts/format.ts --check');
    expect(format?.env?.CLANG_FORMAT).toBe(PINNED_CLANG_FORMAT);
    expect(format?.if).toBeUndefined();
    expect(commands(releaseJobs.verify)).toContain('bin/check');
  });

  it('clang-tidy runs in parallel: scoped to the diff on a PR, everything otherwise', async () => {
    // Sequential over every source it took 10-13 minutes and timed out a PR.
    const steps = ciJobs.static?.steps ?? [];
    const index = (pred: (s: Step) => boolean) => steps.findIndex(pred);
    const tidy = steps.find((s) => s.run === TIDY_COMMAND);

    // A PR lints what its diff reaches; main, the merge queue and a manual run
    // lint everything. The fallback is `--all`, so a new trigger gets the full run.
    expect(tidy?.env?.TIDY_SCOPE).toBe(
      '$' + "{{ github.event_name == 'pull_request' && '--changed' || '--all' }}",
    );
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

    // And the driver is the parallel one: every core unless told otherwise.
    const driver = await Bun.file(`${REPO_ROOT}/scripts/tidy.ts`).text();
    expect(driver).toContain('parseTidyArgs(process.argv.slice(2), availableParallelism())');
    expect(driver).toContain('await runPool(files, jobs, ');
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

/**
 * The nightly QA workflow is not a gate, but it is still CI: the same runner pin,
 * a timeout per job, actions pinned by SHA (a moved tag must not silently change
 * what a scheduled job runs), and it must smoke the corpus rows the manifest flags
 * `nightly` — otherwise the flag lies.
 */
const nightly = await Bun.file(`${REPO_ROOT}/.github/workflows/nightly.yml`).text();
const nightlyJobs = nightly.slice(nightly.indexOf('\njobs:\n'));
const corpus = (await Bun.file(`${REPO_ROOT}/tests/corpus/manifest.json`).json()) as {
  repos: Array<{ name: string; nightly?: boolean }>;
};

describe('nightly QA parity', () => {
  it('runs on the pinned runner, with a timeout on every job', () => {
    const runners = [...nightly.matchAll(/runs-on:\s*(\S+)/g)].map((m) => m[1]);
    expect([...new Set(runners)]).toEqual(['ubuntu-latest']);
    const jobs = [...nightlyJobs.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)];
    expect(jobs.length).toBeGreaterThan(0);
    expect([...nightlyJobs.matchAll(/^ {4}timeout-minutes:/gm)].length).toBe(jobs.length);
  });

  it('pins every action by commit SHA', () => {
    const unpinned = [...nightly.matchAll(/uses:\s*(\S+)/g)]
      .map((m) => m[1] ?? '')
      .filter((u) => !/@[0-9a-f]{40}$/.test(u));
    expect(unpinned).toEqual([]);
  });

  it('smokes exactly the manifest rows flagged nightly, fetching them first', () => {
    const flagged = corpus.repos.filter((r) => r.nightly).map((r) => r.name);
    expect(flagged.length).toBeGreaterThanOrEqual(2);
    expect(nightly).toContain(`bin/qa corpus fetch ${flagged.join(' ')}`);
    expect(nightly).toContain(`bin/qa smoke ${flagged.join(' ')}`);
  });

  it('runs the soak and every libFuzzer target the build defines', async () => {
    expect(nightly).toMatch(/bin\/qa soak \d+/);
    const cmake = [
      await Bun.file(`${REPO_ROOT}/tests/engine/fuzz/CMakeLists.txt`).text(),
      await Bun.file(`${REPO_ROOT}/tests/analysis/CMakeLists.txt`).text(),
    ].join('\n');
    const targets = [...cmake.matchAll(/add_executable\((fuzz_\w+)/g)].map((m) => m[1]);
    expect(targets.length).toBeGreaterThan(0);
    for (const t of targets) expect(nightly).toContain(`target: ${t}`);
  });
});

import { describe, expect, it } from 'bun:test';
import { chmod, mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { GATE_STEPS, stepCommand } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';
import { PINNED_CLANG_FORMAT, PINNED_CLANG_TIDY } from './lib/prereqs.ts';
import { TIDY_CACHE_DIR, TIDY_SHARD_EXPORT_DIR } from './lib/tidy-cache.ts';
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
  'runs-on'?: string;
  needs?: string | string[];
  if?: string;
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
/** Every workflow, discovered: a new file is held to the pins without being listed. */
const workflowFiles = [...new Bun.Glob('*.yml').scanSync(`${REPO_ROOT}/.github/workflows`)].sort();
const allSteps = (
  await Promise.all(
    workflowFiles.map((file) => Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text()),
  )
).flatMap(stepsOf);
/** The tidy job's clang-tidy step: the driver `bin/dev tidy` runs too. */
const TIDY_COMMAND = 'bun run scripts/tidy.ts "$TIDY_SCOPE" --shard "$SHARD"';
/** The detect job's step that sizes the tidy job's matrix. */
const TIDY_PLAN_COMMAND = 'bun run scripts/tidy.ts "$TIDY_SCOPE" --plan';
const TIDY_SCOPE = '$' + "{{ github.event_name == 'pull_request' && '--changed' || '--all' }}";

describe('CI parity', () => {
  it('CI runs every local gate command, starting with the frozen dependency install', () => {
    expect(GATE_STEPS[0]?.argv.join(' ')).toBe('bun install --frozen-lockfile');
    const missing = GATE_STEPS.filter((s) => !ci.includes(stepCommand(s))).map(stepCommand);
    expect(missing).toEqual([]);
  });

  it('CI pins runners deliberately', () => {
    // Changing where CI runs means changing this assertion in the same commit,
    // with a human deciding. A "temporary" runner switch nobody reverses is how
    // a repo's required check goes absent rather than red.
    const runners = [...ci.matchAll(/runs-on:\s*(\S+)/g)].map((m) => m[1]);
    expect(runners.length).toBeGreaterThan(0);
    expect([...new Set(runners)]).toEqual(['ubuntu-latest', '$' + '{{']);
    // One job leaves Linux, on purpose: graph-lite on the release's own macOS
    // and Windows labels (release.yml `native`), so a label change is made in both.
    const offLinux = Object.entries(ciJobs).filter(([, job]) => job['runs-on'] !== 'ubuntu-latest');
    expect(offLinux.map(([id]) => id)).toEqual(['portability']);
    expect(ciJobs.portability?.['runs-on']).toBe('$' + '{{ matrix.runner }}');
    expect(ciJobs.portability?.strategy?.matrix.runner).toEqual(['macos-15', 'windows-2025']);
    const cells = (jobsOf(release).native?.strategy?.matrix.include ?? []) as Array<{
      runner: string;
    }>;
    const releaseRunners = cells.map((cell) => cell.runner);
    for (const runner of ['macos-15', 'windows-2025']) expect(releaseRunners).toContain(runner);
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
    for (const file of ['ci.yml', 'release.yml', 'release-please.yml', 'pr-title.yml']) {
      expect(workflowFiles).toContain(file);
    }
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
      [ciJobs.tidy, PINNED_CLANG_TIDY],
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

    // And the driver is the parallel one: every core unless told otherwise.
    const driver = await Bun.file(`${REPO_ROOT}/scripts/tidy.ts`).text();
    expect(driver).toContain('parseTidyArgs(process.argv.slice(2), availableParallelism())');
    expect(driver).toContain('await runPool(files, jobs, ');
  });

  it('a full clang-tidy run is split across shards that detect plans', async () => {
    // One job over every source took 31-43 minutes and overran its timeout.
    const plan = ciJobs.detect?.steps.find((s) => s.run === TIDY_PLAN_COMMAND);
    const tidy = ciJobs.tidy?.steps.find((s) => s.run === TIDY_COMMAND);
    // Plan and shards must compute one selection: same scope, same base. On a PR
    // detect's job-level BASE_REF is the base branch, as the shard's is.
    expect(plan?.id).toBe('tidy');
    expect(plan?.env).toEqual({ TIDY_SCOPE });
    expect(tidy?.env?.SHARD).toBe('$' + '{{ matrix.shard }}');

    const shards = '$' + '{{ fromJSON(needs.detect.outputs.tidy_shards) }}';
    expect(ciJobs.tidy?.strategy?.matrix.shard).toBe(shards);
    // An empty matrix fails the workflow; a change that reaches no source skips the job.
    expect(ciJobs.tidy?.if).toBe("needs.detect.outputs.tidy_shards != '[]'");
    expect(ci).toContain('tidy_shards: $' + '{{ steps.tidy.outputs.tidy_shards }}');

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
    // Last and `always()`: a red job above must not hide the shards' verdict.
    const names = job?.steps.map((s) => s.name) ?? [];
    expect(names.at(-1)).toBe(grade?.name);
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

    // A shard keeps only its own files' entries; the aggregate merges them. A shard
    // that saved by itself would publish a cache holding a sixth of the files.
    expect(steps.filter((s) => isCache(s, 'save'))).toEqual([]);
    const upload = steps.find((s) => s.uses?.startsWith('actions/upload-artifact@'));
    expect(upload?.if).toBe("github.event_name == 'push' && github.ref == 'refs/heads/main'");
    // The shard's export, never the cache it pruned nothing from (tidy.ts --shard).
    expect(upload?.with?.path).toBe(TIDY_SHARD_EXPORT_DIR);
    // One artifact per shard: a shared name would make the shards overwrite each other.
    expect(upload?.with?.name).toBe('tidy-cache-$' + '{{ strategy.job-index }}');
    expect(steps.indexOf(upload as Step)).toBeGreaterThan(tidy);

    const aggregate = ciJobs.ci?.steps ?? [];
    const onMainClean =
      "github.event_name == 'push' && github.ref == 'refs/heads/main' && needs.tidy.result == 'success'";
    const download = aggregate.find((s) => s.uses?.startsWith('actions/download-artifact@'));
    expect(download?.if).toBe(onMainClean);
    expect(download?.with).toEqual({ pattern: 'tidy-cache-*', path: dir, 'merge-multiple': true });
    const save = aggregate.find((s) => isCache(s, 'save'));
    expect(save?.if).toBe(onMainClean);
    expect(save?.with?.key).toBe(steps[restore]?.with?.key);
    expect(aggregate.indexOf(save as Step)).toBeGreaterThan(aggregate.indexOf(download as Step));
  });

  it('the clang-tidy packages install from cached .debs, with apt as the miss path', async () => {
    // apt stalled for 9 minutes on a mirror; a cache hit touches no network.
    const steps = ciJobs.tidy?.steps ?? [];
    const restore = steps.find((s) => s.uses?.startsWith('actions/cache/restore@'));
    expect(restore?.id).toBe('apt');
    // Outside the checkout: every .deb in there is installed as root.
    const debs = '$' + '{{ runner.temp }}/apt-tidy';
    expect(restore?.with?.path).toBe(debs);
    // What a .deb depends on is what the image already holds: key on the image.
    expect(restore?.with?.key).toBe('apt-tidy-$' + '{{ steps.image.outputs.version }}');
    const install = steps.find((s) => s.name === 'Install toolchain');
    expect(install?.env?.CACHED).toBe('$' + '{{ steps.apt.outputs.cache-hit }}');
    expect(install?.run).toContain('debs="${RUNNER_TEMP}/apt-tidy"');
    const save = steps.find((s) => s.uses?.startsWith('actions/cache/save@'));
    expect(save?.with?.path).toBe(debs);

    // Run the install script itself against a stub `sudo` that records what it
    // was asked to do: the command strings being present proves no control flow.
    const installed = async (cached: string, dpkgExit: number) => {
      const temp = await mkdtemp(join(tmpdir(), 'ulsp-apt-'));
      const log = join(temp, 'sudo.log');
      await Bun.write(
        join(temp, 'bin/sudo'),
        `#!/bin/sh\necho "$1 $2" >> "${log}"\n[ "$1" = dpkg ] && exit ${dpkgExit}\nexit 0\n`,
      );
      await chmod(join(temp, 'bin/sudo'), 0o755);
      const code = await Bun.spawn(['bash', '-c', install?.run ?? 'exit 99'], {
        env: { PATH: `${temp}/bin:${process.env.PATH}`, RUNNER_TEMP: temp, CACHED: cached },
        stdout: 'ignore',
        stderr: 'ignore',
      }).exited;
      const calls = (await Bun.file(log).text()).trim().split('\n');
      await rm(temp, { recursive: true });
      return { code, calls: calls.map((call) => call.split(' ').slice(0, 2).join(' ')) };
    };
    const apt = ['apt-get update', 'apt-get install', 'rm -rf', 'chown -R'];
    expect(await installed('true', 0)).toEqual({ code: 0, calls: ['dpkg --install'] });
    expect(await installed('true', 1)).toEqual({ code: 0, calls: ['dpkg --install', ...apt] });
    expect(await installed('', 0)).toEqual({ code: 0, calls: apt });
    expect(save?.if).toEndWith(
      " && steps.apt.outputs.cache-hit != 'true' && strategy.job-index == 0",
    );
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
    expect([...new Set(runners)]).toEqual(['ubuntu-latest', '$' + '{{']);
    // Only the release-build job leaves Linux; release-parity.test.ts holds its
    // matrix equal to release.yml's.
    const offLinux = Object.entries(jobsOf(nightly))
      .filter(([, job]) => job['runs-on'] !== 'ubuntu-latest')
      .map(([id]) => id);
    expect(offLinux).toEqual(['native']);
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
      await Bun.file(`${REPO_ROOT}/tests/graph-lite/fuzz/CMakeLists.txt`).text(),
    ].join('\n');
    // Named one by one, or in a `foreach(target fuzz_a fuzz_b)` loop (graph-lite).
    const targets = [
      ...[...cmake.matchAll(/add_executable\((fuzz_\w+)/g)].map((m) => m[1]),
      ...[...cmake.matchAll(/foreach\(target ((?:fuzz_\w+\s*)+)\)/g)].flatMap((m) =>
        (m[1] ?? '').trim().split(/\s+/),
      ),
    ];
    expect(targets).toContain('fuzz_load');
    expect(targets.length).toBeGreaterThan(0);
    for (const t of targets) expect(nightly).toContain(`target: ${t}`);
  });

  // The fuzz preset once built no fuzz target at all (tests OFF, fuzz OFF) while
  // the nightly configured by hand: `bin/dev fuzz` and the nightly share it now.
  it('fuzzes through the fuzz preset, which builds the libFuzzer targets', async () => {
    const run = (jobsOf(nightly).fuzz?.steps ?? []).map((s) => s.run ?? '').join('\n');
    expect(run).toContain('cmake --preset fuzz');
    expect(run).toContain('cmake --build --preset fuzz');
    const presets = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()) as {
      configurePresets: Array<{ name: string; cacheVariables?: Record<string, string> }>;
    };
    const vars = presets.configurePresets.find((p) => p.name === 'fuzz')?.cacheVariables;
    expect(vars?.ULSP_BUILD_TESTS).toBe('ON');
    expect(vars?.ULSP_BUILD_FUZZ).toBe('ON');
  });

  it('scores exactly the manifest rows that pin a SCIP indexer, against the release build', () => {
    const pinned = (corpus.repos as Array<{ name: string; scip?: unknown }>)
      .filter((r) => r.scip)
      .map((r) => r.name);
    expect(pinned.length).toBeGreaterThan(0);
    const run = (jobsOf(nightly).scip?.steps ?? []).map((s) => s.run ?? '').join('\n');
    expect(run).toContain(`bin/qa corpus fetch ${pinned.join(' ')}`);
    expect(run).toContain(`bin/qa scip ${pinned.join(' ')}`);
    expect(run).toContain('--preset release');
  });

  // ThreadSanitizer cannot share a build with ASan, so it has no PR lane: the
  // suites labelled `concurrency` (tests/CMakeLists.txt) run under the tsan
  // preset every night. A label nobody runs is a label that lies.
  it('runs the concurrency-labelled suites under the tsan preset', () => {
    const tsan = jobsOf(nightly).tsan;
    expect(tsan).toBeDefined();
    const run = (tsan?.steps ?? []).map((s) => s.run ?? '').join('\n');
    expect(run).toContain('cmake --preset tsan');
    expect(run).toMatch(/ctest --preset tsan .*-L concurrency/);
  });
});

import { describe, expect, it } from 'bun:test';
import { REPO_ROOT } from './lib/git.ts';

interface Job {
  'runs-on'?: string;
  steps: Array<{ name?: string; run?: string }>;
  strategy?: { matrix?: { include?: Array<{ target?: string }> } };
}

const jobsOf = (yaml: string) => (Bun.YAML.parse(yaml) as { jobs: Record<string, Job> }).jobs;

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

function commands(job: Job | undefined): string[] {
  return (job?.steps ?? []).flatMap(({ run }) =>
    (run ?? '')
      .split('\n')
      .map((line) => line.trim())
      .filter((line) => line && !line.startsWith('#')),
  );
}

function coversSmoke(job: Job | undefined, repos: string[]): boolean {
  const steps = commands(job);
  const fetch = steps.indexOf(`bin/qa corpus fetch ${repos.join(' ')}`);
  return fetch >= 0 && steps.indexOf(`bin/qa smoke ${repos.join(' ')}`) > fetch;
}

function runsTsanConcurrency(job: Job | undefined): boolean {
  return commands(job).some((line) =>
    /^ctest --preset tsan(?: -j (?:"\$\(nproc\)"|\d+))? -L concurrency(?: --output-on-failure)?$/.test(
      line,
    ),
  );
}

/**
 * A bare `apt-get update && apt-get install ninja-build` broke the nightly TSan
 * job on Ubuntu 26.04: the update refreshed only packages.microsoft.com, so apt
 * could not resolve ninja-build. Require the same shape as
 * scripts/lib/prereqs.ts installMissing: check the binary first, tolerate a
 * failed index refresh, fail loudly if the install itself fails.
 */
function gatesNinjaInstall(job: Job | undefined): boolean {
  const steps = job?.steps ?? [];
  const toolchain = steps.filter((step) => step.name === 'Install toolchain');
  if (toolchain.length !== 1) return false;
  const lines = commands({ steps: toolchain });
  const expected = [
    'set -euo pipefail',
    'if ! command -v ninja >/dev/null; then',
    'sudo apt-get update -qq || echo "::warning::apt-get update failed; installing from the lists on disk"',
    'sudo apt-get install -y ninja-build',
    'fi',
  ];
  return (
    lines.length === expected.length &&
    lines.every((line, index) => line === expected[index]) &&
    steps.every(
      (step) =>
        step === toolchain[0] || !/\bapt(?:-get)?\b[\s\S]*\bninja-build\b/.test(step.run ?? ''),
    )
  );
}

function fuzzTargets(job: Job | undefined): Array<string | undefined> {
  return (job?.strategy?.matrix?.include ?? []).map(({ target }) => target).sort();
}

function scipRepos(steps: Job['steps']): string[] {
  return steps.flatMap(({ run }) =>
    [...(run ?? '').matchAll(/^ *bin\/qa scip ([\w-]+) *$/gm)].map((m) => m[1] ?? ''),
  );
}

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

  it('gates ninja installation on presence in every Linux job', () => {
    const jobs = Object.entries(jobsOf(nightly)).filter(
      ([, job]) => job['runs-on'] === 'ubuntu-latest',
    );
    expect(jobs.map(([id]) => id)).toEqual(['smoke', 'fuzz', 'soak', 'scip', 'tsan']);
    for (const [, job] of jobs) expect(gatesNinjaInstall(job)).toBe(true);
    // The old step, and every way of half-fixing it, still fails.
    expect(
      gatesNinjaInstall({
        steps: [{ run: 'sudo apt-get update && sudo apt-get install -y ninja-build' }],
      }),
    ).toBe(false);
    expect(
      gatesNinjaInstall({
        steps: [
          {
            name: 'Install toolchain',
            run: [
              'if ! command -v ninja >/dev/null; then',
              'sudo apt-get update -qq',
              'sudo apt-get install -y ninja-build',
              'fi',
            ].join('\n'),
          },
        ],
      }),
    ).toBe(false);
  });

  it('rejects extra Ninja installs and incomplete toolchain steps', () => {
    const gated = (jobsOf(nightly).tsan?.steps ?? []).find((step) =>
      step.run?.includes('if ! command -v ninja'),
    );
    expect(gated).toBeDefined();
    const run = gated?.run ?? '';
    const old = 'sudo apt-get update && sudo apt-get install -y ninja-build';
    for (const steps of [
      [{ run: old }, { name: 'Install toolchain', run }],
      [{ name: 'Install toolchain', run }, { run: old }],
      [{ name: 'Install toolchain', run: `${old}\n${run}` }],
      [{ name: 'Install toolchain', run: `${run}\n${old}` }],
      [{ name: 'Install toolchain', run: run.replace('set -euo pipefail\n', '') }],
      [{ name: 'Install toolchain', run: `${run}\nsudo apt-get install -y ninja-build` }],
    ]) {
      expect(gatesNinjaInstall({ steps })).toBe(false);
    }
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
    expect(coversSmoke(jobsOf(nightly).smoke, flagged)).toBe(true);
  });

  it('rejects a commented smoke command, reversed order and a different TSan label', () => {
    const repos = ['fixture'];
    const fetch = 'bin/qa corpus fetch fixture';
    const smoke = 'bin/qa smoke fixture';
    expect(coversSmoke({ steps: [{ run: `${fetch}\n# ${smoke}` }] }, repos)).toBe(false);
    expect(coversSmoke({ steps: [{ run: `${smoke}\n${fetch}` }] }, repos)).toBe(false);
    expect(
      runsTsanConcurrency({ steps: [{ run: 'ctest --preset tsan -L concurrency-only' }] }),
    ).toBe(false);
  });

  it('rejects a TSan command that excludes the required suite', () => {
    expect(
      runsTsanConcurrency({
        steps: [{ run: 'ctest --preset tsan -L concurrency -LE concurrency' }],
      }),
    ).toBe(false);
  });

  it('ignores commented fuzz matrix entries and compares exact names', () => {
    const yaml = [
      'jobs:',
      '  fuzz:',
      '    strategy:',
      '      matrix:',
      '        include:',
      '          # - target: fuzz_load',
      '          - target: fuzz_load_extra',
    ].join('\n');
    expect(fuzzTargets(jobsOf(yaml).fuzz)).toEqual(['fuzz_load_extra']);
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
    expect(fuzzTargets(jobsOf(nightly).fuzz)).toEqual(targets.sort());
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
    expect(scipRepos(jobsOf(nightly).scip?.steps ?? [])).toEqual(pinned);
    expect(run).toContain('--preset release');
  });

  it('requires one SCIP command per corpus', () => {
    expect(scipRepos([{ run: 'bin/qa scip fastapi django' }])).toEqual([]);
    expect(scipRepos([{ run: 'bin/qa scip fastapi\nbin/qa scip django' }])).toEqual([
      'fastapi',
      'django',
    ]);
  });

  // ThreadSanitizer cannot share a build with ASan, so it has no PR lane: the
  // suites labelled `concurrency` (tests/CMakeLists.txt) run under the tsan
  // preset every night. A label nobody runs is a label that lies.
  it('runs the concurrency-labelled suites under the tsan preset', () => {
    const tsan = jobsOf(nightly).tsan;
    expect(tsan).toBeDefined();
    const run = (tsan?.steps ?? []).map((s) => s.run ?? '').join('\n');
    expect(run).toContain('cmake --preset tsan');
    expect(runsTsanConcurrency(tsan)).toBe(true);
  });
});

import { describe, expect, it } from 'bun:test';
import { REPO_ROOT } from './lib/git.ts';

interface Job {
  'runs-on'?: string;
  needs?: string;
  steps: Array<{
    uses?: string;
    run?: string;
    env?: Record<string, string>;
    with?: Record<string, unknown>;
  }>;
  strategy?: {
    matrix?: { include?: Array<{ target?: string; repo?: string; runner?: string }> };
  };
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
const release = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();
const corpus = (await Bun.file(`${REPO_ROOT}/tests/corpus/manifest.json`).json()) as {
  repos: Array<{ name: string; nightly?: boolean; scip?: unknown }>;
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

function fuzzTargets(job: Job | undefined): Array<string | undefined> {
  return (job?.strategy?.matrix?.include ?? []).map(({ target }) => target).sort();
}

/**
 * The corpus rows a job scores: its matrix, when every cell takes the release binary,
 * then fetches and scores its own `matrix.repo`. Anything else scores none.
 */
function scipRepos(job: Job | undefined): Array<string | undefined> {
  const steps = (job?.steps ?? []).filter(({ env }) => env?.REPO === '$' + '{{ matrix.repo }}');
  const build = commands(job).some((line) =>
    line.startsWith('tar --zstd -xf ulsp-release.tar.zst'),
  );
  const runs = steps.map(({ run }) => run?.trim());
  const scored =
    runs.length === 2 &&
    runs[0] === 'bin/qa corpus fetch "$REPO"' &&
    runs[1] === 'bin/qa scip "$REPO" --allow-project-build' &&
    steps[1]?.env?.ULSP_BIN === 'build/release/ulsp';
  return build && scored ? (job?.strategy?.matrix?.include ?? []).map(({ repo }) => repo) : [];
}

describe('nightly QA parity', () => {
  it('installs Ninja only when the runner image has none, in every Linux job that builds', () => {
    // The image ships it; an unconditional apt step fails a night for a package
    // that was already there (#197). `binary` needs two packages the image lacks.
    const jobs = Object.entries(jobsOf(nightly)).filter(
      ([id, job]) =>
        !['native', 'binary'].includes(id) && commands(job).some((line) => line.includes('cmake ')),
    );
    expect(jobs.map(([id]) => id)).toEqual(['fuzz', 'tsan']);
    for (const [id, job] of jobs) {
      const steps = job.steps.filter(({ run }) => run?.includes('ninja-build'));
      expect({ id, steps: steps.length }).toEqual({ id, steps: 1 });
      for (const present of [true, false]) {
        const stubs = `command() { return ${present ? 0 : 1}; }; sudo() { echo "$*"; }`;
        const result = Bun.spawnSync(['bash', '-ec', `${stubs}\n${steps[0]?.run}`]);
        expect({ id, code: result.exitCode }).toEqual({ id, code: 0 });
        expect(result.stdout.toString()).toBe(
          present ? '' : 'apt-get update\napt-get install -y ninja-build\n',
        );
      }
    }
  });

  it('builds the release binary once, and hands that one to every job that runs it', () => {
    const jobs = jobsOf(nightly);
    const users = Object.entries(jobs).filter(([, job]) =>
      job.steps.some(({ env }) => env?.ULSP_BIN !== undefined),
    );
    expect(users.map(([id]) => id)).toEqual(['smoke', 'soak', 'scip']);
    const builds = (job: Job) => commands(job).filter((line) => line.includes('--preset release'));
    expect(Object.keys(jobs).filter((id) => builds(jobs[id] as Job).length > 0)).toEqual([
      'binary',
    ]);
    expect(Object.values(jobs).flatMap(builds)).toEqual([
      'cmake --preset release && cmake --build --preset release --target ulsp',
    ]);

    // Named by commit, packed as a tar: an artifact drops the execute bit.
    const name = 'ulsp-release-$' + '{{ github.sha }}';
    const upload = jobs.binary?.steps.find(({ uses }) => uses?.includes('upload-artifact@'));
    expect(upload?.with).toMatchObject({ name, 'if-no-files-found': 'error' });
    const packed = commands(jobs.binary).find((line) => line.startsWith('tar '));
    expect(packed).toContain(` -cf ${upload?.with?.path} build/release/ulsp `);
    expect(packed).toEndWith('build/release/graph-lite/libgraph-lite.so*');
    for (const [id, job] of users) {
      const at = job.steps.findIndex(({ uses }) => uses?.includes('download-artifact@'));
      const first = job.steps.findIndex(({ env }) => env?.ULSP_BIN !== undefined);
      expect({ id, needs: job.needs, from: job.steps[at]?.with?.name }).toEqual({
        id,
        needs: 'binary',
        from: name,
      });
      expect(job.steps[at + 1]?.run).toBe(
        `tar --zstd -xf ${upload?.with?.path} && build/release/ulsp --version`,
      );
      expect(at + 1).toBeLessThan(first);
      for (const { env } of job.steps)
        expect([undefined, 'build/release/ulsp']).toContain(env?.ULSP_BIN);
    }
  });

  it('runs on the pinned runner, with a timeout on every job', () => {
    const runners = [...nightly.matchAll(/runs-on:\s*(\S+)/g)].map((m) => m[1]);
    expect([...new Set(runners)]).toEqual(['ubuntu-latest', '$' + '{{', 'macos-15']);
    // Two jobs leave Linux: the release builds (release-parity.test.ts holds their
    // matrix equal to release.yml's) and the engine suite on macOS, below.
    const offLinux = Object.entries(jobsOf(nightly))
      .filter(([, job]) => job['runs-on'] !== 'ubuntu-latest')
      .map(([id]) => id);
    expect(offLinux).toEqual(['native', 'macos']);
    const jobs = [...nightlyJobs.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)];
    expect(jobs.length).toBeGreaterThan(0);
    expect([...nightlyJobs.matchAll(/^ {4}timeout-minutes:/gm)].length).toBe(jobs.length);
  });

  it("runs the engine's suite on macOS, on the release's own arm64 runner", () => {
    // No other lane runs a test on macOS: the darwin release builds compile no
    // suite, and ci.yml's macOS cell builds graph-lite alone. Without this job
    // the FSEvents backend is code that has only ever been compiled.
    const job = jobsOf(nightly).macos;
    const cells = jobsOf(release).native?.strategy?.matrix?.include ?? [];
    expect(cells.find((cell) => cell.target === 'darwin-arm64')?.runner).toBe(job?.['runs-on']);
    // The driver builds the dev preset and runs all of ctest (native-build.ts).
    expect(commands(job).at(-1)).toBe('bun run scripts/release/native-build.ts --macos-dev');
    expect(job?.steps.filter((step) => 'if' in step)).toEqual([]);
    expect(job?.needs).toBeUndefined();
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
    const pinned = corpus.repos.filter((r) => r.scip).map((r) => r.name);
    expect(pinned.length).toBeGreaterThan(0);
    expect(scipRepos(jobsOf(nightly).scip).sort()).toEqual(pinned.sort());
  });

  it('counts no SCIP row whose cell does not build, fetch and score it', () => {
    const job = jobsOf(nightly).scip as Job;
    const without = (text: string) => ({
      ...job,
      steps: job.steps.filter(({ run }) => !run?.includes(text)),
    });
    for (const step of ['tar --zstd', 'corpus fetch', 'bin/qa scip'])
      expect({ step, repos: scipRepos(without(step)) }).toEqual({ step, repos: [] });
    const other = { run: 'bin/qa scip fastapi --allow-project-build', env: job.steps.at(-2)?.env };
    expect(scipRepos({ ...job, steps: [...without('bin/qa scip').steps, other] })).toEqual([]);
    expect(scipRepos({ ...job, steps: job.steps.toReversed() })).toEqual([]);
  });

  it('fuzzes each target for 30 minutes, inside the job timeout', () => {
    expect(nightly.match(/-max_total_time=\d+/g)).toEqual(['-max_total_time=1800']);
    expect(/^ {2}fuzz:[\s\S]*?timeout-minutes: (\d+)/m.exec(nightlyJobs)?.[1]).toBe('60');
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

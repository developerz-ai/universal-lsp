import { describe, expect, it } from 'bun:test';

import {
  DEEP_GROUPS,
  DEEP_STEPS,
  deepJobs,
  FUZZ_PARTS,
  FUZZ_SECONDS,
  OLDEST_GCC,
  PULLED,
  SCIP_REPOS,
  SMOKE_REPOS,
  stepsOfJob,
} from './deep.ts';
import { fuzzTargets, fuzzTargetsIn } from './fuzz.ts';
import { GATE_STEPS, stepCommand, whyNotRun } from './gate.ts';
import { REPO_ROOT } from './git.ts';
import { partOf } from './part.ts';

/**
 * The deep run is the only place these checks run. A corpus row, a fuzz target or a
 * label the run does not reach is one that reports nothing, which is what green looks like.
 */
const corpus = (await Bun.file(`${REPO_ROOT}/tests/corpus/manifest.json`).json()) as {
  repos: Array<{ name: string; deep?: boolean; scip?: object }>;
};
const commands = DEEP_STEPS.map(stepCommand);
const at = (command: string) => {
  const index = commands.indexOf(command);
  expect({ command, found: index >= 0 }).toEqual({ command, found: true });
  return index;
};

describe('the deep run', () => {
  it('smokes exactly the manifest rows flagged deep, on the release build, after fetching them', () => {
    const flagged = corpus.repos.filter((r) => r.deep).map((r) => r.name);
    expect(flagged.length).toBeGreaterThanOrEqual(2);
    expect([...SMOKE_REPOS].sort()).toEqual(flagged.sort());
    const smoke = at(`env ULSP_BIN=build/release/ulsp bin/qa smoke ${SMOKE_REPOS.join(' ')}`);
    const fetch = commands.findIndex((c) => c.startsWith('bin/qa corpus fetch '));
    for (const repo of [...SMOKE_REPOS, ...SCIP_REPOS])
      expect(commands[fetch]?.split(' ')).toContain(repo);
    expect(fetch).toBeLessThan(smoke);
    expect(at('cmake --build --preset release --target ulsp')).toBeLessThan(smoke);
  });

  it('pulls projects of the list of pulls, on the release build', async () => {
    const { projects } = (await Bun.file(`${REPO_ROOT}/tests/corpus/pulls.json`).json()) as {
      projects: Array<{ name: string }>;
    };
    for (const name of PULLED) expect(projects.map((p) => p.name)).toContain(name);
    const pull = at(`env ULSP_BIN=build/release/ulsp bin/qa pull ${PULLED.join(' ')}`);
    expect(at('cmake --build --preset release --target ulsp')).toBeLessThan(pull);
  });

  it('scores exactly the manifest rows that pin a SCIP indexer', () => {
    const pinned = corpus.repos.filter((r) => r.scip);
    expect(pinned.length).toBeGreaterThan(0);
    const scored = commands.flatMap((c) => / bin\/qa scip (\S+)/.exec(c)?.[1] ?? []);
    expect(scored.sort()).toEqual(pinned.map((r) => r.name).sort());
  });

  it('builds ulsp with the oldest GCC that CONTRIBUTING.md promises, and asks it something', async () => {
    const promised = /GCC (\d+)\+/.exec(await Bun.file(`${REPO_ROOT}/CONTRIBUTING.md`).text())?.[1];
    expect(OLDEST_GCC).toBe(Number(promised));
    const order = [
      `cmake --preset release -B build/gcc${promised} -DCMAKE_C_COMPILER=gcc-${promised} -DCMAKE_CXX_COMPILER=g++-${promised}`,
      `cmake --build build/gcc${promised} --target ulsp`,
      `bun run scripts/binary-smoke.ts build/gcc${promised}/ulsp`,
    ].map(at);
    expect(order).toEqual([...order].sort((a, b) => a - b));
  });

  it('soaks, and runs the concurrency suites under the tsan preset, whole', () => {
    at('env ULSP_BIN=build/release/ulsp bin/qa soak 10 --repo universal-lsp');
    const order = [
      'cmake --preset tsan',
      'cmake --build --preset tsan',
      'bun run scripts/ctest.ts --preset tsan -L concurrency',
    ].map(at);
    expect(order).toEqual([...order].sort((a, b) => a - b));
  });

  it('proves on the dev build that the tests of one process do not lean on each other', () => {
    const order = [
      'cmake --preset dev',
      'cmake --build --preset dev',
      'bun run scripts/ctest.ts --preset dev --shuffle 3',
    ].map(at);
    expect(order).toEqual([...order].sort((a, b) => a - b));
  });

  it('fuzzes every target the build defines for half an hour, through the fuzz preset', async () => {
    at(`bin/dev fuzz all ${FUZZ_SECONDS}`);
    expect(FUZZ_SECONDS).toBe(1800);
    expect(fuzzTargets()).toEqual(
      [
        ...['fuzz_download', 'fuzz_extract', 'fuzz_git_index', 'fuzz_gitignore'],
        ...['fuzz_hook_pattern', 'fuzz_jsonrpc', 'fuzz_load', 'fuzz_ops'],
        ...['fuzz_position', 'fuzz_repo_files', 'fuzz_roundtrip', 'fuzz_types'],
      ].sort(),
    );
    // Every file that links libFuzzer is one the list is read from.
    const linked = [...new Bun.Glob('tests/**/CMakeLists.txt').scanSync({ cwd: REPO_ROOT })];
    const texts = await Promise.all(linked.map((f) => Bun.file(`${REPO_ROOT}/${f}`).text()));
    expect(texts.flatMap(fuzzTargetsIn).sort()).toEqual(fuzzTargets());
    // Of one part of the tree, by the name of its directory.
    expect(fuzzTargets('graph-lite')).toEqual(['fuzz_load', 'fuzz_ops', 'fuzz_roundtrip']);
    const parts = ['analysis', 'engine', 'graph-lite'].flatMap((part) => fuzzTargets(part));
    expect(parts.sort()).toEqual(fuzzTargets());
    expect(fuzzTargets('fuzz_ops')).toEqual(['fuzz_ops']);
    const presets = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()) as {
      configurePresets: Array<{ name: string; cacheVariables?: Record<string, string> }>;
    };
    const vars = presets.configurePresets.find((p) => p.name === 'fuzz')?.cacheVariables;
    expect(vars).toMatchObject({ ULSP_BUILD_TESTS: 'ON', ULSP_BUILD_FUZZ: 'ON' });
  });

  it('reads targets named one by one or in a loop, and none that is commented out', () => {
    expect(
      fuzzTargetsIn(
        '  add_executable(fuzz_b b.cpp)\n# add_executable(fuzz_c c.cpp)\nforeach(target fuzz_a fuzz_d)\n',
      ),
    ).toEqual(['fuzz_a', 'fuzz_b', 'fuzz_d']);
    // A loop that is not closed is not one, and is told so at once however long its names are.
    expect(fuzzTargetsIn(`foreach(target ${'fuzz_'.repeat(2000)}x`)).toEqual([]);
  });

  it('gives each part of the targets a core of its own: a runner has four', () => {
    const parts = Array.from({ length: FUZZ_PARTS }, (_, i) =>
      partOf(fuzzTargets(), { index: i + 1, total: FUZZ_PARTS }),
    );
    expect(parts.flat()).toEqual(fuzzTargets());
    // Five of them take an hour, beside a build of 20 minutes. Fix: raise FUZZ_PARTS.
    expect(parts.filter((part) => part.length > 4)).toEqual([]);
  });

  it('says why a step does not run here: left out on purpose, or its program is missing', () => {
    const step = { id: 'x', label: 'a check', argv: ['x'], scope: 'full' as const };
    const missing = () => null;
    expect(whyNotRun(step, missing)).toBeUndefined();
    const needing = { ...step, tool: { bin: 'x', fix: 'apt install x' } };
    expect(whyNotRun(needing, () => '/usr/bin/x')).toBeUndefined();
    expect(whyNotRun(needing, missing)).toMatch(
      /^a check: x is not installed.*Fix: apt install x$/,
    );
    expect(whyNotRun({ ...step, leftOut: 'runs elsewhere' })).toBe('a check: runs elsewhere');
  });

  it('shares no step id with the gate, so --from names one step', () => {
    const ids = [...GATE_STEPS, ...DEEP_STEPS].map(({ id }) => id);
    expect(ids.filter((id, i) => ids.indexOf(id) !== i)).toEqual([]);
  });
});

describe('the jobs of the deep run', () => {
  const jobs = deepJobs().map(({ group }) => group);
  const inJob = (group: string) => (stepsOfJob(group) ?? []).map(({ id }) => id);

  it('are one for each group, or one for each part of it, under a name that no other has', () => {
    expect(new Set(jobs).size).toBe(jobs.length);
    expect(jobs.filter((job) => job.startsWith('fuzz'))).toEqual(['fuzz-1', 'fuzz-2', 'fuzz-3']);
    const whole = jobs.map((job) => job.replace(/-\d+$/, ''));
    expect([...new Set(whole)]).toEqual(Object.keys(DEEP_GROUPS));
  });

  it('run every step of `bin/check --deep`, and a step in parts once a part', () => {
    const ran = jobs.flatMap((job) => stepsOfJob(job) ?? []);
    expect([...new Set(ran.map(({ id }) => id))].sort()).toEqual(
      DEEP_STEPS.map(({ id }) => id).sort(),
    );
    for (const { id, parts, argv } of DEEP_STEPS) {
      if (parts === undefined) continue;
      expect(ran.filter((step) => step.id === id).map(({ argv }) => argv)).toEqual(
        Array.from({ length: parts }, (_, i) => [...argv, '--part', `${i + 1}/${parts}`]),
      );
    }
  });

  it('build what they ask, before they ask it', () => {
    const release = ['deep-configure', 'deep-build'];
    expect(inJob('answers')).toEqual([
      ...['deep-corpus', ...release, 'deep-smoke', 'deep-typing', 'deep-python-names'],
      'deep-pull',
    ]);
    expect(inJob('scip').slice(0, 4)).toEqual(['deep-tools', 'deep-corpus', ...release]);
    expect(inJob('scip')).toHaveLength(4 + SCIP_REPOS.length);
    expect(inJob('soak')).toEqual([...release, 'deep-soak']);
    expect(inJob('shuffle')).toEqual(['deep-dev-configure', 'deep-dev-build', 'deep-shuffle']);
    const saves = ['deep-dev-configure', 'deep-random-saves-build', 'deep-random-saves'];
    for (const part of [1, 2]) expect(inJob(`random-saves-${part}`)).toEqual(saves);
  });

  it('configure what the step after them configures again, as main does for its cache', () => {
    for (const { group, preset, cache, cc } of deepJobs()) {
      const own = (stepsOfJob(group) ?? []).map(stepCommand);
      const configured = own.includes(`cmake --preset ${preset}`);
      expect({ group, configured }).toEqual({ group, configured: preset !== '' });
      // ci.yml fills `release` with gcc, and `dev-clang` with clang.
      const lane = { release: ['release', 'gcc'], dev: ['dev-clang', 'clang'] }[preset];
      if (lane !== undefined) expect({ group, lane: [cache, cc] }).toEqual({ group, lane });
    }
  });

  it('are none by the name of a group in parts, or by one that is not there', () => {
    for (const group of ['fuzz', 'fuzz-4', 'answers-1', 'nothing'])
      expect(stepsOfJob(group)).toBeUndefined();
  });
});

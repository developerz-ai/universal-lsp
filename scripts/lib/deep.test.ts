import { describe, expect, it } from 'bun:test';

import { DEEP_STEPS, FUZZ_SECONDS, OLDEST_GCC, PULLED, SCIP_REPOS, SMOKE_REPOS } from './deep.ts';
import { fuzzTargets, fuzzTargetsIn } from './fuzz.ts';
import { GATE_STEPS, stepCommand, whyNotRun } from './gate.ts';
import { REPO_ROOT } from './git.ts';

/**
 * `bin/check --deep` is the only place these checks run. A corpus row, a fuzz target or a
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
  });

  it('sorts mixed declarations with an indented multiline loop', () => {
    const cmake = [
      '\tforeach(target fuzz_z',
      '    fuzz_a\t fuzz_c',
      '  )',
      '\tadd_executable(fuzz_b b.cpp)',
    ].join('\r\n');
    expect(fuzzTargetsIn(cmake)).toEqual(['fuzz_a', 'fuzz_b', 'fuzz_c', 'fuzz_z']);
  });

  it('discards incomplete and invalid loops without hiding later declarations', () => {
    const cmake = [
      'foreach(target fuzz_incomplete',
      '  foreach(target fuzz_invalid not_a_fuzz_target)',
      '  add_executable(fuzz_b b.cpp)',
      '  foreach(target fuzz_a)',
      'foreach(target fuzz_unclosed',
    ].join('\n');
    expect(fuzzTargetsIn(cmake)).toEqual(['fuzz_a', 'fuzz_b']);
  });

  it('does not report a partial target name', () => {
    expect(fuzzTargetsIn('add_executable(fuzz_prefix-extra a.cpp)')).toEqual([]);
  });

  it('publishes executable targets only after their commands close', () => {
    const cmake = [
      'add_executable(fuzz_unclosed a.cpp',
      '  add_executable(fuzz_valid',
      '    b.cpp)',
      'add_executable(fuzz_unclosed_at_eof c.cpp # )',
    ].join('\n');
    expect(fuzzTargetsIn(cmake)).toEqual(['fuzz_valid']);
  });

  it('ignores bracket comments until the matching delimiter', () => {
    const cmake = [
      '  #== not a bracket comment',
      '  #[[',
      '    add_executable(fuzz_hidden a.cpp)',
      '  ]]',
      'message(STATUS "example") #[==[',
      '  foreach(target fuzz_hidden_too)',
      '  ]=]',
      '  add_executable(fuzz_still_hidden b.cpp)',
      ']==]',
      'add_executable(fuzz_valid c.cpp)',
      '#[=[',
      'add_executable(fuzz_hidden_at_eof d.cpp)',
    ].join('\n');
    expect(fuzzTargetsIn(cmake)).toEqual(['fuzz_valid']);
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

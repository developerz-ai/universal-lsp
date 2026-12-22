import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { LANE_JOBS } from '../suite-costs.ts';
import { run } from './cmd.ts';
import { GATE_STEPS } from './gate.ts';
import { REPO_ROOT, trackedFiles } from './git.ts';
import {
  discoveredTargets,
  listedTests,
  listingProblems,
  OBJECT_SECONDS,
  parseCosts,
  parseCtestLog,
  parseShard,
  partition,
  type Suite,
  selection,
  shardArgv,
} from './suite-shards.ts';

// A hang guard: one test configures a throwaway project and asks ctest about it.
setDefaultTimeout(60_000);

const COSTS = 'scripts/lib/suite-costs.json';
const table = await Bun.file(`${REPO_ROOT}/${COSTS}`).json();
const gate = (id: string) => GATE_STEPS.find((step) => step.id === id)?.argv ?? [];

const suite = (name: string, seconds: number, ...objects: string[]): Suite => ({
  name,
  seconds,
  objects: new Set(objects),
});
const objects = (prefix: string, count: number) =>
  Array.from({ length: count }, (_, i) => `${prefix}${i}.cpp.o`);

describe('the shard plan', () => {
  // Shaped like the real suite: some need the engine's whole library, most a part of it.
  const engine = objects('engine/', 200);
  const analysis = objects('analysis/', 90);
  const suites = Array.from({ length: 60 }, (_, i) => {
    const own = `tests/${i}.cpp.o`;
    if (i % 3 === 0) return suite(`engine_${i}_test`, 1 + (i % 7) * 9, own, ...engine, ...analysis);
    if (i % 3 === 1) return suite(`analysis_${i}_test`, 2 + (i % 5) * 20, own, ...analysis);
    return suite(`core_${i}_test`, 0.1, own, ...engine.slice(0, 20));
  });
  const cost = (names: string[], rest: string[] = []) => {
    const mine = suites.filter((s) => names.includes(s.name));
    const compiled = new Set([...rest, ...mine.flatMap((s) => [...s.objects])]);
    return mine.reduce((sum, s) => sum + s.seconds, 0) + compiled.size * OBJECT_SECONDS;
  };

  it('puts every suite in exactly one shard, whatever the costs say', () => {
    const odd = [...suites, suite('huge_test', 90_000), suite('free_test', 0.1)];
    for (const total of [1, 2, 3, 6, 62]) {
      const groups = partition(odd, total);
      expect(groups).toHaveLength(total);
      expect(groups.flat().sort()).toEqual(odd.map((s) => s.name).sort());
    }
  });

  it('is the same plan in every shard, whatever order the tree is read in', () => {
    expect(partition([...suites].reverse(), 5)).toEqual(partition(suites, 5));
  });

  it('compiles less twice than a plan by test time alone would', () => {
    // The suites of the analysis layer share a shard, and it compiles none of the engine's rest.
    const groups = partition(suites, 3);
    const compiled = groups.map((names) =>
      suites.filter((s) => names.includes(s.name)).flatMap((s) => [...s.objects]),
    );
    const without = compiled.filter((mine) => !mine.includes('engine/199.cpp.o'));
    expect(without.length).toBeGreaterThan(0);
    // No shard is far over an even share of the time, everything compiled once.
    const even = (cost(suites.map((s) => s.name)) + 2 * engine.length * OBJECT_SECONDS) / 3;
    expect(Math.max(...groups.map((names) => cost(names)))).toBeLessThan(even * 1.15);
  });

  it('finds the pair of shards that share the most, though a little more room hides it', () => {
    // At 8.2 s a shard, the first and third suite fill one; at 11.5 s the first takes the second
    // in too, and then two suites fit nowhere. A bisection that saw 11.5 fail never tried 8.2.
    const four = [
      suite('a_test', 0.1, '1', '2', '3'),
      suite('b_test', 0.1, '1', '4', '5'),
      suite('c_test', 0.1, '2', '3', '6'),
      suite('d_test', 0.1, '4', '5', '7'),
    ];
    expect(partition(four, 2)).toEqual([
      ['a_test', 'c_test'],
      ['b_test', 'd_test'],
    ]);
  });

  it('refuses more shards than suites, before it looks for a split', () => {
    // `plan dev 100000` ran for hours, a hundredth of an even share of next to nothing at a time.
    expect(() => partition(suites, 100_000)).toThrow(
      /100000 shards of 60 suite\(s\).*ask for fewer/,
    );
    const alone = partition(suites, suites.length);
    expect(alone.flat().sort()).toEqual(suites.map((s) => s.name).sort());
  });

  it('starts shard 1 with what no suite owns', () => {
    const rest = new Set(objects('bench/', 400));
    const [first = [], second = []] = partition(suites, 2, rest);
    expect(cost(first)).toBeLessThan(cost(second));
    expect(Math.abs(cost(first, [...rest]) - cost(second))).toBeLessThan(cost(second) * 0.15);
  });

  it('shard 1 builds everything but what others own, and runs every test they do not', () => {
    const groups = [['a_test'], ['b_test', 'c_test'], ['d_test']];
    const outputs = [
      'bin/ulsp',
      'lib/x.o',
      'other/x.o',
      ...'abcd'.split('').map((c) => `t/${c}_test`),
    ];
    expect(selection(groups, { index: 1, total: 3 }, outputs)).toEqual({
      build: ['bin/ulsp', 'lib/x.o', 'other/x.o', 't/a_test'],
      owns: ['a_test'],
      ctest: ['-E', '^(b_test|c_test|d_test)(\\.|_NOT_BUILT$)'],
    });
    expect(selection(groups, { index: 2, total: 3 }, outputs)).toEqual({
      build: ['b_test', 'c_test'],
      owns: ['b_test', 'c_test'],
      ctest: ['-R', '^(b_test|c_test)(\\.|_NOT_BUILT$)'],
    });
    // One shard is the local gate: no filter at all.
    expect(selection([['a_test']], { index: 1, total: 1 }, outputs)).toEqual({
      owns: ['a_test'],
      ctest: [],
    });
    expect(() => selection(groups, { index: 1, total: 2 })).toThrow(/plan of 3 shard/);
  });

  it('leaves out the suites another run has, and still runs what it does not know', () => {
    const outputs = ['t/a_test', 't/late_test.exe', 'bin/ulsp.exe'];
    expect(selection([['a_test']], { index: 1, total: 1 }, outputs, ['late_test'])).toEqual({
      build: ['t/a_test', 'bin/ulsp.exe'],
      owns: ['a_test'],
      ctest: ['-E', '^(late_test)(\\.|_NOT_BUILT$)'],
    });
  });

  it("runs the local gate's own build and test commands, with the shard appended", () => {
    const whole = selection([['a_test']], { index: 1, total: 1 });
    expect(shardArgv('asan', whole)).toEqual({
      build: gate('asan-build'),
      test: gate('asan-test'),
    });
    expect(shardArgv('dev', whole)).toEqual({ build: gate('build'), test: gate('test') });
    expect(gate('asan-build').join(' ')).toBe('cmake --build --preset asan');
    expect(gate('asan-test').join(' ')).toBe('ctest --preset asan');
    const second = selection([['a_test'], ['b_test']], { index: 2, total: 2 });
    expect(shardArgv('asan', second)).toEqual({
      build: [...gate('asan-build'), '--target', 'b_test'],
      test: [...gate('asan-test'), '-R', '^(b_test)(\\.|_NOT_BUILT$)'],
    });
  });

  it('selects every test exactly once across the shards, asked of ctest itself', async () => {
    // A filter misread by ctest is the silent shape: every shard green, tests never
    // run. `plain` and `a_test.version` are bare add_test: no shard's plan names them.
    const names = [
      'a_test.S.One',
      'a_test.S.Two',
      'a_test.version',
      'ab_test.S.One',
      'b_test.P/S.One/0',
      'c_test.S.One',
      'plain',
      'c_test_extra.S.One',
      // As a suite another shard builds is registered in this one.
      'b_test_NOT_BUILT',
    ];
    const root = await mkdtemp(join(tmpdir(), 'ulsp-suite-shards-'));
    try {
      await Bun.write(
        `${root}/src/CMakeLists.txt`,
        [
          'cmake_minimum_required(VERSION 3.24)',
          'project(shards NONE)',
          'enable_testing()',
          // As gtest_discover_tests registers one, but for the bare ones.
          ...names.map((name) => {
            const bare = /version$|^plain$|_NOT_BUILT$/.test(name);
            return `add_test(NAME ${name} COMMAND true${bare ? '' : ` --gtest_filter=${name}`})`;
          }),
        ]
          .join('\n')
          .concat('\n'),
      );
      const configure = await run(['cmake', '-S', `${root}/src`, '-B', `${root}/build`]);
      if (configure.code !== 0) throw new Error(`cmake failed:\n${configure.stderr}`);
      const groups = [['a_test'], ['ab_test', 'c_test'], ['b_test']];
      const ran: string[] = [];
      for (let index = 1; index <= 3; index++) {
        const chosen = selection(groups, { index, total: 3 });
        const listed = await run([
          'ctest',
          '--test-dir',
          `${root}/build`,
          '--show-only=json-v1',
          ...chosen.ctest,
        ]);
        if (listed.code !== 0) throw new Error(`ctest failed:\n${listed.stderr}`);
        const mine = listedTests(listed.stdout);
        // Its own suite unbuilt is a problem; another shard's is not its to see.
        expect(listingProblems(mine, chosen.owns)).toHaveLength(index === 3 ? 1 : 0);
        // What no shard owns runs in shard 1, never in another.
        const names = mine.map(({ name }) => name);
        if (index > 1) expect(names).not.toContain('plain');
        ran.push(...names);
      }
      expect(ran.sort()).toEqual([...names].sort());
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });

  it('refuses a shard that would go green over a suite it did not run', () => {
    const found = (name: string) => ({ name, command: ['/b/x', `--gtest_filter=${name}`] });
    const both = [found('a_test.S.One'), found('b_test.S.One')];
    expect(listingProblems(both, ['a_test', 'b_test'])).toEqual([]);
    // Not built: gtest_discover_tests registers one placeholder for the binary.
    expect(
      listingProblems([found('a_test.S.One'), { name: 'b_test_NOT_BUILT' }], ['a_test']),
    ).toEqual(['b_test_NOT_BUILT: the binary was not built, so none of its tests are registered']);
    // Discovered, and every one of them DISABLED: ctest lists it, runs none and is green.
    const off = { ...found('b_test.S.One'), properties: [{ name: 'DISABLED', value: true }] };
    const none = ['b_test: ctest lists no test of this suite that is enabled'];
    expect(listingProblems([found('a_test.S.One'), off], ['a_test', 'b_test'])).toEqual(none);
    expect(listingProblems([off, found('b_test.S.Two')], ['b_test'])).toEqual([]);
    // Built, and discovered nothing, or filtered away by a regex that misses it. A bare add_test
    // with the suite's name is not one of its tests.
    const bare = { name: 'b_test.version', command: ['/b/ulsp', '--version'] };
    expect(listingProblems([found('a_test.S.One'), bare], ['a_test', 'b_test'])).toEqual(none);
  });
});

describe('the shard inputs', () => {
  it('reads the suites from the configured tree, and refuses a name it cannot quote', () => {
    const testfile = [
      'include("/w/build/asan/tests/engine/engine_pool_test[1]_include.cmake")',
      'include("/w/build/asan/tests/engine/engine_pool_test_labels.cmake")',
      'add_test([=[engine_cli_smoke.version]=] "/w/build/asan/ulsp" "--version")',
      'include("/w/build/asan/tests/engine/engine_arena_test[1]_include.cmake")',
    ].join('\n');
    expect(discoveredTargets([testfile, testfile])).toEqual([
      'engine_arena_test',
      'engine_pool_test',
    ]);
    expect(() =>
      discoveredTargets(['include("/w/build/asan/tests/a.b|c[1]_include.cmake")']),
    ).toThrow(/'a\.b\|c' is not letters, digits and underscores/);
  });

  it('reads the include names CMake 4.5 writes: <target>_<hash>_include.cmake', () => {
    const testfile = [
      'include("/w/build/asan/tests/engine/engine_pool_test_e3b0c442_include.cmake")',
      'include("/w/build/asan/tests/engine/engine_arena_test_0a1b2c3d_include.cmake")',
    ].join('\n');
    expect(discoveredTargets([testfile])).toEqual(['engine_arena_test', 'engine_pool_test']);
  });

  it('reads a shard as <index>/<total>, 1-based', () => {
    expect(parseShard('2/6')).toEqual({ index: 2, total: 6 });
    for (const bad of ['0/6', '7/6', '2', '2/', 'a/b', '2/6/1', '']) {
      expect(() => parseShard(bad)).toThrow(/expected <index>\/<total>/);
    }
  });

  it('knows most of the suites there are, in every lane that is split', async () => {
    const registered: string[] = [];
    for (const file of await trackedFiles(['*CMakeLists.txt']))
      for (const [, name = ''] of (await Bun.file(`${REPO_ROOT}/${file}`).text()).matchAll(
        /^ulsp_add_test\((\w+)/gm,
      ))
        registered.push(name);
    expect(registered.length).toBeGreaterThan(100);
    expect(Object.keys(table).sort()).toEqual(Object.keys(LANE_JOBS).sort());
    const fix =
      '(gh run view <id> --log; gh run view <id2> --log) | bun run scripts/suite-costs.ts';
    for (const lane of Object.keys(LANE_JOBS)) {
      const costs = parseCosts(table[lane], lane);
      const unknown = registered.filter((name) => !(name in costs));
      const stale = unknown.length > registered.length / 5;
      expect({ lane, fix, stale }).toEqual({ lane, fix, stale: false });
    }
  });

  it('holds the costs to positive seconds per suite', () => {
    expect(() => parseCosts({ a_test: 0 }, 'x.json')).toThrow(/'a_test' costs 0/);
    expect(() => parseCosts({ a_test: '3' }, 'x.json')).toThrow(/'a_test' costs "3"/);
    expect(() => parseCosts([], 'x.json')).toThrow(/x\.json: expected an object/);
    expect(() => parseCosts({}, 'x.json')).toThrow(/x\.json: expected an object/);
  });

  it('records a suite as the sum of its tests, each the mean of the runs given', () => {
    const line = (name: string, verdict: string, secs: string) =>
      `ASan + UBSan (1/6)\tTest\t2026-12-14T11:49:45.1Z  3/90 Test  #3: ${name} ...   ${verdict} ${secs} sec`;
    const log = [
      line('a_test.S.One', 'Passed', '2.00'),
      line('a_test.S.Two', 'Passed', '1.00'),
      line('a_test.S.One', 'Passed', '4.00'),
      line('b_test.S.One', '***Failed', '0.01'),
      'ASan + UBSan (1/6)\tTest\t2026-12-14T11:49:45.1Z       Start  3: a_test.S.One',
    ].join('\n');
    expect(parseCtestLog(log)).toEqual({ a_test: 4, b_test: 0.1 });
  });

  it('reads a parameterized test as older and newer CMakes list it', () => {
    const line = (shown: string) =>
      `1/2 Test #7: q_test.L/Q.Decides/elixir${shown} ....   Passed    9.00 sec`;
    expect(parseCtestLog(line(''))).toEqual({ q_test: 9 });
    expect(parseCtestLog(line('  # GetParam() = "elixir"'))).toEqual({ q_test: 9 });
  });
});

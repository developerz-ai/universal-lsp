import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import {
  discoveredTargets,
  listedTests,
  listingProblems,
  parseCosts,
  parseCtestLog,
  parseShard,
  partition,
  selection,
  shardArgv,
  UNMEASURED_COST,
  WHOLE_TREE_HANDICAP,
} from './asan-shards.ts';
import { run } from './cmd.ts';
import { GATE_STEPS } from './gate.ts';
import { REPO_ROOT } from './git.ts';

// A hang guard: one test configures a throwaway project and asks ctest about it.
setDefaultTimeout(60_000);

const COSTS = 'scripts/lib/asan-costs.json';
const costs = parseCosts(await Bun.file(`${REPO_ROOT}/${COSTS}`).json(), COSTS);
const gate = (id: string) => GATE_STEPS.find((step) => step.id === id)?.argv ?? [];

describe('the ASan shard plan', () => {
  it('puts every suite in exactly one shard, whatever the costs say', () => {
    const targets = ['d_test', 'a_test', 'c_test', 'b_test', 'unmeasured_test', 'a_test'];
    for (const total of [1, 2, 3, 6, 9]) {
      const groups = partition(targets, { a_test: 50, b_test: 400, c_test: 0.1 }, total);
      expect(groups).toHaveLength(total);
      expect(groups.flat().sort()).toEqual([...new Set(targets)].sort());
    }
  });

  it('is the same plan in every shard: a function of names, costs and count alone', () => {
    const targets = Object.keys(costs);
    const shuffled = [...targets].reverse();
    expect(partition(shuffled, costs, 6)).toEqual(partition(targets, costs, 6));
  });

  it('balances by cost, shard 1 starting ahead by what its whole-tree build costs', () => {
    // The costliest suite never opens in shard 1: it is already the handicap ahead.
    expect(WHOLE_TREE_HANDICAP).toBe(120);
    const groups = partition(['big', 'mid', 'small'], { big: 500, mid: 300, small: 30 }, 2);
    // big -> 2 (0 < 120), mid -> 1 (120 < 500), small -> 1 (420 < 500).
    expect(groups).toEqual([['mid', 'small'], ['big']]);
    // An unmeasured suite still lands somewhere, at a nominal cost.
    expect(partition(['new_test'], {}, 3).flat()).toEqual(['new_test']);
    expect(UNMEASURED_COST).toBeGreaterThan(0);
  });

  it('keeps the measured suite within a shard of each other', () => {
    // The costliest suite bounds the longest shard: no plan can split a binary.
    const shards = 6;
    const load = (group: string[]) => group.reduce((sum, t) => sum + (costs[t] as number), 0);
    const loads = partition(Object.keys(costs), costs, shards).map(load);
    loads[0] = (loads[0] as number) + WHOLE_TREE_HANDICAP;
    const mean = loads.reduce((sum, l) => sum + l, 0) / shards;
    const costliest = Math.max(...Object.values(costs));
    expect(Math.max(...loads)).toBeLessThanOrEqual(Math.max(costliest, mean * 1.1));
    expect(Math.min(...loads)).toBeGreaterThanOrEqual(mean * 0.8);
  });

  it('shard 1 builds everything and runs what no other shard owns; the rest build their own', () => {
    const groups = [['a_test'], ['b_test', 'c_test'], ['d_test']];
    expect(selection(groups, { index: 1, total: 3 })).toEqual({
      build: [],
      owns: ['a_test'],
      ctest: ['-E', '^(b_test|c_test|d_test)\\.'],
    });
    expect(selection(groups, { index: 2, total: 3 })).toEqual({
      build: ['b_test', 'c_test'],
      owns: ['b_test', 'c_test'],
      ctest: ['-R', '^(b_test|c_test)\\.'],
    });
    // One shard is the local gate: no filter at all.
    expect(selection([['a_test']], { index: 1, total: 1 }).ctest).toEqual([]);
    expect(() => selection(groups, { index: 1, total: 2 })).toThrow(/plan of 3 shard/);
  });

  it("runs the local gate's own build and test commands, with the shard appended", () => {
    const whole = selection([['a_test']], { index: 1, total: 1 });
    expect(shardArgv(whole)).toEqual({ build: gate('asan-build'), test: gate('asan-test') });
    expect(gate('asan-build').join(' ')).toBe('cmake --build --preset asan');
    expect(gate('asan-test').join(' ')).toBe('ctest --preset asan');
    const second = selection([['a_test'], ['b_test']], { index: 2, total: 2 });
    expect(shardArgv(second)).toEqual({
      build: [...gate('asan-build'), '--target', 'b_test'],
      test: [...gate('asan-test'), '-R', '^(b_test)\\.'],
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
    ];
    const root = await mkdtemp(join(tmpdir(), 'ulsp-asan-shards-'));
    try {
      await Bun.write(
        `${root}/src/CMakeLists.txt`,
        [
          'cmake_minimum_required(VERSION 3.24)',
          'project(shards NONE)',
          'enable_testing()',
          ...names.map((name) => `add_test(NAME ${name} COMMAND true)`),
        ]
          .join('\n')
          .concat('\n'),
      );
      const configure = await run(['cmake', '-S', `${root}/src`, '-B', `${root}/build`]);
      if (configure.code !== 0) throw new Error(`cmake failed:\n${configure.stderr}`);
      const groups = partition(['a_test', 'ab_test', 'b_test', 'c_test'], {}, 3);
      const ran: string[] = [];
      for (let index = 1; index <= 3; index++) {
        const chosen = selection(groups, { index, total: 3 });
        const listed = await run(['ctest', '--test-dir', `${root}/build`, '-N', ...chosen.ctest]);
        if (listed.code !== 0) throw new Error(`ctest failed:\n${listed.stderr}`);
        const mine = listedTests(listed.stdout);
        expect(listingProblems(mine, chosen.owns)).toEqual([]);
        // What no shard owns runs in shard 1, never in another.
        if (index > 1) expect(mine).not.toContain('plain');
        ran.push(...mine);
      }
      expect(ran.sort()).toEqual([...names].sort());
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });

  it('refuses a shard that would go green over a suite it did not run', () => {
    expect(listingProblems(['a_test.S.One', 'b_test.S.One'], ['a_test', 'b_test'])).toEqual([]);
    // Not built: gtest_discover_tests registers one placeholder for the binary.
    expect(listingProblems(['a_test.S.One', 'b_test_NOT_BUILT'], ['a_test'])).toEqual([
      'b_test_NOT_BUILT: the binary was not built, so none of its tests are registered',
    ]);
    // Built, and discovered nothing — or filtered away by a regex that misses it.
    expect(listingProblems(['a_test.S.One'], ['a_test', 'b_test'])).toEqual([
      'b_test: ctest lists no test of this suite',
    ]);
  });
});

describe('the ASan shard inputs', () => {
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

  it('holds the checked-in costs to positive seconds per suite', () => {
    expect(Object.keys(costs).length).toBeGreaterThan(100);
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

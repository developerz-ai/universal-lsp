import { describe, expect, it } from 'bun:test';

import { UNKNOWN_BASE } from './affected.ts';
import { type CiEvent, type Plan, type PlanInput, planCi, tidyMost } from './ci-plan.ts';

const plan = (event: CiEvent, changed: string[], facts: Partial<PlanInput> = {}) =>
  planCi({
    event,
    changed,
    portable: changed,
    releaseOnly: false,
    proven: false,
    reach: 'narrow',
    ...facts,
  });
const ENGINE = ['engine/src/lsp/hierarchy.cpp', 'tests/engine/lsp/hierarchy_test.cpp'];
const CLANG_PR = [
  { compiler: 'clang', shard: '1/2' },
  { compiler: 'clang', shard: '2/2' },
];
const ASAN = ['1/4', '2/4', '3/4', '4/4'];
const lanes = ({ subsystems: _, ...rest }: Plan) => rest;
const NOTHING = {
  dev: [],
  asan: [],
  build: false,
  portability: [],
  tidy: undefined,
  fill: [],
  share: false,
};
/** Jobs that compile a cache's objects whole. */
const filled = (...caches: string[]) => caches.map((cache) => ({ cache, shard: '1/1' }));
const WINDOWS_WHOLE = { runner: 'windows-2025', suite: 'whole', shard: '1/1', graph_lite: false };
/** `macos-15 platform 1/2`, `+` for a cell that also builds graph-lite on its own. */
const cells = ({ portability }: Plan) =>
  portability.map(
    ({ runner, suite, shard, graph_lite }) =>
      `${runner} ${suite} ${shard}${graph_lite ? ' +' : ''}`,
  );

describe('which lanes a CI run needs', () => {
  it('a narrow engine pull request assigns both clang shards and keeps the other gates', () => {
    expect(lanes(plan('pull_request', ENGINE))).toEqual({
      ...NOTHING,
      dev: CLANG_PR,
      asan: ASAN,
      build: true,
      tidy: '--changed',
    });
  });

  it('keeps both clang shards and splits macOS when most of the engine is to compile again', () => {
    const wide = plan('pull_request', [...ENGINE, 'CMakePresets.json'], { reach: 'wide' });
    expect(wide).toMatchObject({
      dev: CLANG_PR,
      asan: ASAN,
      build: true,
      tidy: '--changed',
      fill: [{ cache: 'release', shard: '2/2' }],
      share: true,
    });
    // graph-lite's own build rides with the shard that builds less.
    expect(cells(wide)).toEqual([
      'macos-15 platform 1/2',
      'macos-15 platform 2/2 +',
      'windows-2025 platform 1/2',
      'windows-2025 platform 2/2 +',
    ]);
  });

  it('shares out the objects then, on a pull request alone: main keeps what one job compiled', () => {
    const wide = { reach: 'wide' } as const;
    const pull = plan('pull_request', ENGINE, wide);
    expect(pull).toMatchObject({ share: true, fill: [{ cache: 'release', shard: '2/2' }] });
    for (const event of ['push', 'merge_group', 'workflow_dispatch'] as const)
      expect({ event, share: plan(event, ENGINE, wide).share }).toEqual({ event, share: false });
    expect(plan('pull_request', ['docs/spec.md'], wide)).toMatchObject({ share: false, fill: [] });
  });

  it('splits Windows, the slowest at the tests themselves, when little is to compile too', () => {
    const narrow = plan('pull_request', [...ENGINE, 'CMakePresets.json']);
    expect(cells(narrow)).toEqual([
      'macos-15 platform 1/1 +',
      'windows-2025 platform 1/2',
      'windows-2025 platform 2/2 +',
    ]);
    expect(tidyMost(narrow)).toBe(8);
  });

  it('a docs-only pull request builds nothing', () => {
    expect(lanes(plan('pull_request', ['docs/spec.md']))).toEqual({
      ...NOTHING,
      tidy: '--changed',
    });
  });

  it('a version bump runs the guards alone, on every event', () => {
    const bump = ['CMakeLists.txt', 'engine/include/engine/version.h', 'CHANGELOG.md'];
    for (const event of ['pull_request', 'push', 'workflow_dispatch', 'merge_group'] as const) {
      const released = plan(event, bump, { releaseOnly: true });
      expect({ event, ...lanes(released) }).toEqual({ event, ...NOTHING });
      // The same files with anything more in them run everything.
      expect(plan(event, bump).build).toBe(true);
    }
  });

  it('a proven push runs what the pull request did not, and refreshes every cache', () => {
    expect(lanes(plan('push', ENGINE, { proven: true }))).toEqual({
      ...NOTHING,
      dev: [{ compiler: 'gcc', shard: '1/1' }],
      portability: [WINDOWS_WHOLE],
      // What is not replayed: the files the merge brought. The next pull request starts there.
      tidy: '--all',
      fill: filled('dev-clang', 'asan', 'release'),
    });
    // The pull request's own cells left out the suites that say the same on every system.
    const mac = plan('push', ['engine/src/watch/fsevents.cpp'], { proven: true });
    expect(cells(mac)).toEqual(['macos-15 whole 1/1', 'windows-2025 whole 1/1']);
    // This one it ran whole: graph-lite alone, on macOS.
    const model = plan('push', ['graph-lite/src/model.cpp'], { proven: true });
    expect(cells(model)).toEqual(['windows-2025 whole 1/1 +']);
    expect(lanes(plan('push', ['docs/spec.md'], { proven: true }))).toEqual(NOTHING);
  });

  it('a push nobody proved, the merge queue and a manual run do everything', () => {
    for (const event of ['push', 'merge_group', 'workflow_dispatch'] as const) {
      const wide = plan(event, ENGINE, { reach: 'wide' });
      expect(wide).toEqual(plan(event, ENGINE));
      expect({ event, ...lanes(wide) }).toEqual({
        event,
        dev: [
          { compiler: 'clang', shard: '1/1' },
          { compiler: 'gcc', shard: '1/1' },
        ],
        asan: ASAN,
        build: true,
        portability: [WINDOWS_WHOLE as Plan['portability'][number]],
        tidy: '--all',
        // No ASan shard compiles every object; only a push saves what it compiled.
        fill: event === 'push' ? filled('asan') : [],
        share: false,
      });
    }
  });

  it('only a push can be proven: a claim on any other event changes nothing', () => {
    for (const event of ['pull_request', 'merge_group', 'workflow_dispatch'] as const)
      expect(plan(event, ENGINE, { proven: true })).toEqual(plan(event, ENGINE));
  });

  it('an unknown base runs every lane there is', () => {
    const all = plan('push', [UNKNOWN_BASE]);
    expect(all.dev.map(({ compiler }) => compiler)).toEqual(['clang', 'gcc']);
    expect(cells(all)).toEqual(['macos-15 whole 1/1 +', 'windows-2025 whole 1/1 +']);
    expect(all).toMatchObject({ build: true, tidy: '--all', fill: filled('asan') });
  });

  it('asks a cell only of the files one can see, and every other lane of all of them', () => {
    // A CMakeLists.txt that lists one more test (portable-change.ts).
    const changed = [...ENGINE, 'tests/engine/lsp/CMakeLists.txt'];
    expect(cells(plan('pull_request', changed))).not.toEqual([]);
    const seen = plan('pull_request', changed, { portable: ENGINE });
    expect(cells(seen)).toEqual([]);
    expect(seen.asan).toHaveLength(4);
  });
});

import { describe, expect, it } from 'bun:test';

import { UNKNOWN_BASE } from './affected.ts';
import { type CiEvent, type Plan, planCi } from './ci-plan.ts';

const plan = (event: CiEvent, changed: string[], facts: { bump?: true; proven?: true } = {}) =>
  planCi({
    event,
    changed,
    releaseOnly: facts.bump ?? false,
    proven: facts.proven ?? false,
  });
const ENGINE = ['engine/src/lsp/hierarchy.cpp', 'tests/engine/lsp/hierarchy_test.cpp'];
const lanes = ({ subsystems: _, ...rest }: Plan) => rest;
const NOTHING = {
  compilers: [],
  build: false,
  portability: [],
  macosEngine: false,
  tidy: undefined,
  fill: false,
};

describe('which lanes a CI run needs', () => {
  it('an engine pull request: clang, ASan and release, and clang-tidy on what it reaches', () => {
    expect(lanes(plan('pull_request', ENGINE))).toEqual({
      compilers: ['clang'],
      build: true,
      portability: [],
      macosEngine: false,
      tidy: '--changed',
      fill: false,
    });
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
      expect({ event, ...lanes(plan(event, bump, { bump: true })) }).toEqual({ event, ...NOTHING });
      // The same files with anything more in them run everything.
      expect(plan(event, bump).build).toBe(true);
    }
  });

  it('a proven push runs what the pull request did not: gcc, Windows, and the caches', () => {
    expect(lanes(plan('push', ENGINE, { proven: true }))).toEqual({
      compilers: ['gcc'],
      build: false,
      portability: ['windows-2025'],
      macosEngine: false,
      tidy: undefined,
      fill: true,
    });
    // Its pull request already ran both cells.
    for (const file of ['graph-lite/src/model.cpp', 'engine/src/watch/rdcw.cpp']) {
      const { portability, compilers } = plan('push', [file], { proven: true });
      expect({ file, portability, compilers }).toEqual({
        file,
        portability: [],
        compilers: ['gcc'],
      });
    }
    expect(lanes(plan('push', ['docs/spec.md'], { proven: true }))).toEqual(NOTHING);
  });

  it('a push nobody proved, the merge queue and a manual run do everything', () => {
    for (const event of ['push', 'merge_group', 'workflow_dispatch'] as const)
      expect({ event, ...lanes(plan(event, ENGINE)) }).toEqual({
        event,
        compilers: ['clang', 'gcc'],
        build: true,
        portability: ['windows-2025'],
        macosEngine: false,
        tidy: '--all',
        fill: false,
      });
  });

  it('only a push can be proven: a claim on any other event changes nothing', () => {
    for (const event of ['pull_request', 'merge_group', 'workflow_dispatch'] as const)
      expect(plan(event, ENGINE, { proven: true })).toEqual(plan(event, ENGINE));
  });

  it('an unknown base runs every lane there is', () => {
    expect(lanes(plan('push', [UNKNOWN_BASE]))).toEqual({
      compilers: ['clang', 'gcc'],
      build: true,
      portability: ['macos-15', 'windows-2025'],
      macosEngine: true,
      tidy: '--all',
      fill: false,
    });
  });

  it('runs the engine suite on macOS for code macOS runs differently, and not for other code', () => {
    const suite = (file: string) => {
      const { portability, macosEngine } = plan('pull_request', [file]);
      return { file, portability, macosEngine };
    };
    for (const file of [
      'engine/src/watch/fsevents.cpp',
      'engine/src/cache/marker_posix.cpp',
      'engine/src/core/private_dir_acl_mac.hpp',
    ])
      expect(suite(file)).toEqual({ file, portability: ['macos-15'], macosEngine: true });
    const persistence = 'graph-lite/src/persistence_replace.cpp';
    expect(suite(persistence)).toMatchObject({ macosEngine: true });
    // The build itself: a change to how the engine compiles can break only Apple's build.
    for (const file of [
      'CMakeLists.txt',
      'cmake/Warnings.cmake',
      'engine/CMakeLists.txt',
      'CMakePresets.json',
      'third_party/manifest.json',
    ])
      expect(suite(file)).toMatchObject({ file, macosEngine: true });
    // CI's own files are no build input: the Linux lanes check them.
    for (const file of ['.github/workflows/ci.yml', 'scripts/asan-shard.ts'])
      expect(suite(file)).toMatchObject({ file, macosEngine: false });
    const model = 'graph-lite/src/model.cpp';
    expect(suite(model)).toEqual({
      file: model,
      portability: ['macos-15', 'windows-2025'],
      macosEngine: false,
    });
  });
});

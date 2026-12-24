import { describe, expect, it } from 'bun:test';
import {
  MACOS_SOURCES,
  macosEngine,
  PORTABILITY_DRIVERS,
  PORTABILITY_RUNNERS,
  WINDOWS_SOURCE,
} from './lib/affected.ts';
import { planCi } from './lib/ci-plan.ts';
import { REPO_ROOT, trackedFiles } from './lib/git.ts';
import { importClosure } from './lib/script-imports.ts';
import { PLATFORM_SUITES, platformNeutral } from './lib/suite-shards.ts';

/**
 * What a change asks of macOS and Windows, and that the cells do it. A cell that does not run
 * looks like a green one, so everything that names a system has to bring its cell by itself.
 */
interface Step {
  name?: string;
  run?: string;
  if?: string;
}
interface Job {
  steps: Step[];
  if?: string;
  needs?: string[];
}
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const ciJobs = (Bun.YAML.parse(ci) as { jobs: Record<string, Job> }).jobs;
const steps = ciJobs.portability?.steps ?? [];

/** What `detect` plans for a diff a cell can see, on a pull request or a push to main: shards aside. */
const cells = (files: string[], pullRequest: boolean) => {
  const { portability } = planCi({
    event: pullRequest ? 'pull_request' : 'push',
    changed: files,
    portable: files,
    releaseOnly: false,
    proven: false,
    reach: 'narrow',
  });
  return [...new Set(portability.map(({ runner, suite }) => `${runner} ${suite}`))];
};
/** A preprocessor line that names a system. */
const SYSTEM =
  /^\s*#\s*(?:if|ifdef|ifndef|elif)\b.*\b(?:_WIN32|__APPLE__|__linux__|__unix__|_MSC_VER)\b/m;
const BOTH = PORTABILITY_RUNNERS.map((runner) => `${runner} platform`);

describe('the portability cells', () => {
  it('build and test what the plan names, with the release scripts', () => {
    const native = 'bun run scripts/release/native-build.ts';
    const part = '"$SUITE" "$SHARD"';
    expect(steps.flatMap((s) => (s.run?.startsWith(native) ? [[s.if, s.run]] : []))).toEqual([
      ['matrix.graph_lite', `${native} --graph-lite`],
      ["matrix.suite != 'none'", `${native} "$PLATFORM" build ${part}`],
      ["matrix.suite != 'none'", `${native} "$PLATFORM" test ${part}`],
    ]);
    expect(ciJobs.ci?.needs).toContain('portability');
  });

  it('Windows runs the whole suite for every build off a pull request', () => {
    // main, the merge queue and a manual run: the verdict a release waits for.
    expect(cells(['engine/src/transport.cpp'], false)).toEqual(['windows-2025 whole']);
    expect(cells(['plugins/lua/plugin.lua'], false)).toEqual(['windows-2025 whole']);
    expect(cells(['engine/src/watch/fsevents.cpp'], false)).toEqual([
      'macos-15 whole',
      'windows-2025 whole',
    ]);
    expect(cells(['docs/engine/daemon.md'], false)).toEqual([]);
  });

  it('a pull request runs a system only when its diff names that system', () => {
    // 17 to 20 minutes on nearly every pull request was the required check's longest lane.
    expect(cells(['engine/src/transport.cpp'], true)).toEqual([]);
    for (const file of [
      'engine/src/daemon/socket_win.cpp',
      'tests/engine/daemon/process_win.hpp',
      'engine/src/runner/windows_stdio.cpp',
      'engine/src/watch/rdcw.cpp',
    ])
      expect({ file, cells: cells([file], true) }).toEqual({
        file,
        cells: ['windows-2025 platform'],
      });
    for (const file of [
      'engine/src/watch/fsevents.cpp',
      'engine/src/cache/marker_posix.cpp',
      'engine/src/core/private_dir_acl_mac.hpp',
    ])
      expect({ file, cells: cells([file], true) }).toEqual({ file, cells: ['macos-15 platform'] });
    // A file of Linux's own beside macOS's needs neither.
    expect(cells(['engine/src/watch/inotify.cpp'], true)).toEqual([]);
    // graph-lite: on its own on macOS, whose persistence is POSIX's; Windows runs it too.
    expect(cells(['graph-lite/src/model.cpp'], true)).toEqual([
      'macos-15 none',
      'windows-2025 platform',
    ]);
    expect(cells(['docs/engine/daemon.md'], true)).toEqual([]);
    // A word that only contains one is not one.
    for (const file of ['engine/src/index/sliding_window.cpp', 'engine/src/rewind.cpp'])
      expect({ file, windows: WINDOWS_SOURCE.test(file) }).toEqual({ file, windows: false });
  });

  it("runs both for how everything is built, what the cells run, and every suite's helpers", () => {
    for (const file of [
      'CMakeLists.txt',
      'CMakePresets.json',
      'cmake/CompilerWarnings.cmake',
      'engine/CMakeLists.txt',
      'tests/engine/lsp/CMakeLists.txt',
      // Its flags are those of suites the cells do run (PLATFORM_SUITES).
      'tests/analysis/CMakeLists.txt',
      'tests/plugins/CMakeLists.txt',
      'third_party/manifest.json',
      'tests/support/test_record.cpp',
      ...PORTABILITY_DRIVERS,
    ])
      expect({ file, cells: cells([file], true) }).toEqual({ file, cells: BOTH });
    // Not for CI's other scripts, nor a sample of a language that is CMake.
    for (const file of [
      'scripts/tidy.ts',
      'scripts/lib/gate.ts',
      'tests/plugins/cmake/CMakeLists.txt',
    ])
      expect({ file, cells: cells([file], true) }).toEqual({ file, cells: [] });
  });

  it('knows every script of the cells that has code for one system', async () => {
    const tree = await trackedFiles();
    const run = steps.flatMap((s) => [...(s.run ?? '').matchAll(/scripts\/[\w/-]+\.(?:ts|sh)/g)]);
    const entries = [...new Set([...run.map(([path]) => path), 'scripts/suite-shard.ts'])];
    const closure = await importClosure(
      REPO_ROOT,
      entries.filter((path) => path.endsWith('.ts')),
    );
    const missed: string[] = [];
    for (const file of closure) {
      if (file === 'scripts/lib/prereqs.ts') continue; // Imported for a version; asks nothing there.
      const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
      if (/process\.platform/.test(text) && !PORTABILITY_DRIVERS.includes(file)) missed.push(file);
    }
    expect(missed).toEqual([]);
    expect(entries.filter((path) => !PORTABILITY_DRIVERS.includes(path))).toEqual([]);
    expect(PORTABILITY_DRIVERS.filter((path) => !tree.includes(path))).toEqual([]);
  });
});

describe("the suites a pull request's cells leave out", () => {
  it('are those whose code asks nothing of the system it runs on', async () => {
    // One that does and is not in PLATFORM_SUITES would run on macOS and Windows after the merge.
    const asks: string[] = [];
    const left: string[] = [];
    for (const dir of ['tests/analysis', 'tests/plugins']) {
      const lists = await Bun.file(`${REPO_ROOT}/${dir}/CMakeLists.txt`).text();
      for (const [, name = '', body = ''] of lists.matchAll(/^ulsp_add_test\((\w+)([^)]*)\)/gm)) {
        left.push(name);
        const open = [...body.matchAll(/[\w/]+\.cpp/g)].map(([source]) => `${dir}/${source}`);
        const seen = new Set(open);
        for (let file = open.pop(); file !== undefined; file = open.pop()) {
          const path = `${REPO_ROOT}/${file}`;
          if (!(await Bun.file(path).exists())) continue;
          const text = await Bun.file(path).text();
          if (SYSTEM.test(text) && !asks.includes(name)) asks.push(name);
          for (const [, header = ''] of text.matchAll(/^#include "([^"]+)"/gm)) {
            const near = `${file.slice(0, file.lastIndexOf('/'))}/${header}`;
            if (!seen.has(near)) open.push(near);
            seen.add(near);
          }
        }
      }
    }
    expect(left.length).toBeGreaterThan(20);
    // How deep a walk may go is the stack's; its tests are all in one suite (walk_limits.hpp).
    expect([...asks, 'analysis_types_limits_test'].sort()).toEqual([...PLATFORM_SUITES].sort());
    expect(left.filter((name) => !platformNeutral(name)).sort()).toEqual(
      [...PLATFORM_SUITES].sort(),
    );
    expect(platformNeutral('engine_daemon_process_test')).toBe(false);
    expect(platformNeutral('graph_lite_persistence_windows_test')).toBe(false);
  });
});

describe('the sources of one system', () => {
  it('knows every source a CMake file compiles on Windows alone', async () => {
    // A Windows-only source the pattern misses would reach main with no Windows build
    // of the pull request that changed it: `watch/rdcw.cpp` was exactly that.
    const sources: string[] = [];
    for (const file of await trackedFiles(['*CMakeLists.txt'])) {
      if (file.startsWith('tests/plugins/')) continue; // Samples of the language.
      const dir = file.slice(0, -'CMakeLists.txt'.length);
      const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
      // The body of each `if(WIN32)`, up to the branch that ends it.
      for (const [, body = ''] of text.matchAll(
        /^\s*if\(WIN32\)\n([\s\S]*?)^\s*(?:else|endif)/gm,
      )) {
        for (const [source] of body.matchAll(/[\w/]+\.(?:cpp|hpp|c|h)\b/g)) {
          sources.push(`${dir}${source}`);
        }
      }
    }
    expect(sources).toContain('engine/src/watch/rdcw.cpp');
    expect(sources.filter((source) => !WINDOWS_SOURCE.test(source))).toEqual([]);
    expect(sources.filter((source) => cells([source], true).length === 0)).toEqual([]);
  });

  it('knows every file that names macOS, and every source built there alone', async () => {
    // One it misses would reach a release with no run of the suite on the code it changed.
    const named: string[] = [];
    for (const file of await trackedFiles([
      'engine',
      'graph-lite',
      'analysis',
      'daemon',
      'cli',
      'tests',
    ])) {
      if (!/\.(?:cpp|hpp|c|h)$/.test(file) || /^tests\/plugins\/|third_party\//.test(file))
        continue;
      if (/\b__APPLE__\b/.test(await Bun.file(`${REPO_ROOT}/${file}`).text())) named.push(file);
    }
    expect(named).toContain('engine/src/workspace/dir_reader_posix.cpp');
    const engine = await Bun.file(`${REPO_ROOT}/engine/CMakeLists.txt`).text();
    const apple = /^elseif\(APPLE\)\n([\s\S]*?)^else/m.exec(engine)?.[1] ?? '';
    const built = [...apple.matchAll(/src\/[\w/]+\.cpp/g)].map(([source]) => `engine/${source}`);
    expect(built).toContain('engine/src/watch/fsevents.cpp');
    expect([...named, ...built].filter((file) => !macosEngine([file]))).toEqual([]);
    // Each prefix still names something: a file that moved takes its entry with it.
    const tree = await trackedFiles();
    expect(MACOS_SOURCES.filter((path) => !tree.some((file) => file.startsWith(path)))).toEqual([]);
  });
});

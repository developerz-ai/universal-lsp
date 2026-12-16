import { expect, it } from 'bun:test';
import {
  computeAffected,
  MACOS_SOURCES,
  macosEngine,
  PORTABILITY_RUNNERS,
  portabilityRunners,
  WINDOWS_SOURCE,
} from './lib/affected.ts';
import { REPO_ROOT, trackedFiles } from './lib/git.ts';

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

it('tests the daemon on the Windows runner in the portability matrix', () => {
  const test = ciJobs.portability?.steps.find((s) => s.run?.includes('--windows-dev'));
  expect(test?.if).toBe("matrix.runner == 'windows-2025'");
  expect(test?.run).toBe('bun run scripts/release/native-build.ts --windows-dev');
  const standalone = ciJobs.portability?.steps.find(
    (s) => s.name === 'Build graph-lite standalone',
  );
  expect(standalone?.if).toBe("contains(needs.detect.outputs.subsystems, 'graph-lite')");
  expect(ciJobs.ci?.needs).toContain('portability');
  expect(ciJobs.portability?.if).toBe("needs.detect.outputs.portability_runners != '[]'");
});

/** The cells `detect` plans for a diff, on a pull request or on any other event. */
const cells = (files: string[], pullRequest: boolean) =>
  portabilityRunners(computeAffected(files).subsystems, files, pullRequest);

it('runs the Windows engine suite for every build off a pull request', () => {
  // main, the merge queue and a manual run: the verdict a release waits for.
  expect(cells(['engine/src/transport.cpp'], false)).toEqual(['windows-2025']);
  expect(cells(['plugins/lua/plugin.lua'], false)).toEqual(['windows-2025']);
  expect(cells(['graph-lite/src/model.cpp'], false)).toEqual([...PORTABILITY_RUNNERS]);
  expect(cells(['docs/engine/daemon.md'], false)).toEqual([]);
});

it('runs it on a pull request only when the diff names Windows or graph-lite code', () => {
  // 6-12 minutes on every PR was the required check's longest lane by far.
  expect(cells(['engine/src/transport.cpp'], true)).toEqual([]);
  expect(cells(['engine/src/daemon/socket_win.cpp'], true)).toEqual(['windows-2025']);
  expect(cells(['engine/src/transport.cpp', 'tests/engine/daemon/process_win.hpp'], true)).toEqual([
    'windows-2025',
  ]);
  expect(cells(['engine/src/runner/windows_stdio.cpp'], true)).toEqual(['windows-2025']);
  expect(cells(['engine/src/watch/rdcw.cpp'], true)).toEqual(['windows-2025']);
  // A file of Linux's own beside macOS's needs neither.
  expect(cells(['engine/src/watch/inotify.cpp'], true)).toEqual([]);
  // graph-lite keeps both cells; a build-config change widens to every subsystem, so it does too.
  expect(cells(['graph-lite/src/model.cpp'], true)).toEqual([...PORTABILITY_RUNNERS]);
  expect(cells(['CMakePresets.json'], true)).toEqual([...PORTABILITY_RUNNERS]);
  expect(cells(['scripts/release/native-build.ts'], true)).toEqual([...PORTABILITY_RUNNERS]);
  expect(cells(['docs/engine/daemon.md'], true)).toEqual([]);
  // A word that only contains one is not one.
  for (const file of ['engine/src/index/sliding_window.cpp', 'engine/src/rewind.cpp']) {
    expect({ file, windows: WINDOWS_SOURCE.test(file) }).toEqual({ file, windows: false });
  }
});

it('knows every source a CMake file compiles on Windows alone', async () => {
  // A Windows-only source the pattern misses would reach main with no Windows build
  // of the pull request that changed it: `watch/rdcw.cpp` was exactly that.
  const sources: string[] = [];
  for (const file of await trackedFiles(['*CMakeLists.txt'])) {
    if (file.startsWith('tests/plugins/')) continue; // Samples of the language.
    const dir = file.slice(0, -'CMakeLists.txt'.length);
    const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
    // The body of each `if(WIN32)`, up to the branch that ends it.
    for (const [, body = ''] of text.matchAll(/^\s*if\(WIN32\)\n([\s\S]*?)^\s*(?:else|endif)/gm)) {
      for (const [source] of body.matchAll(/[\w/]+\.(?:cpp|hpp|c|h)\b/g)) {
        sources.push(`${dir}${source}`);
      }
    }
  }
  expect(sources).toContain('engine/src/watch/rdcw.cpp');
  expect(sources.filter((source) => !WINDOWS_SOURCE.test(source))).toEqual([]);
  expect(sources.filter((source) => cells([source], true).length === 0)).toEqual([]);
});

it('detect tells the planner which event the run is for', async () => {
  // GITHUB_EVENT_NAME is set by Actions on every run; nothing in ci.yml passes it.
  const detector = await Bun.file(`${REPO_ROOT}/scripts/changed.ts`).text();
  expect(detector).toContain('const event = GITHUB_EVENT_NAME as CiEvent;');
});

it('knows every file that names macOS, and every source a CMake file compiles there alone', async () => {
  // One it misses would reach a release with no run of the suite on the code it changed.
  const listed = (file: string) => macosEngine([file]);
  const named: string[] = [];
  for (const file of await trackedFiles([
    'engine',
    'graph-lite',
    'analysis',
    'daemon',
    'cli',
    'tests',
  ])) {
    if (!/\.(?:cpp|hpp|c|h)$/.test(file) || /^tests\/plugins\/|third_party\//.test(file)) continue;
    if (/\b__APPLE__\b/.test(await Bun.file(`${REPO_ROOT}/${file}`).text())) named.push(file);
  }
  expect(named).toContain('engine/src/workspace/dir_reader_posix.cpp');
  const engine = await Bun.file(`${REPO_ROOT}/engine/CMakeLists.txt`).text();
  const apple = /^elseif\(APPLE\)\n([\s\S]*?)^else/m.exec(engine)?.[1] ?? '';
  const built = [...apple.matchAll(/src\/[\w/]+\.cpp/g)].map(([source]) => `engine/${source}`);
  expect(built).toContain('engine/src/watch/fsevents.cpp');
  expect([...named, ...built].filter((file) => !listed(file))).toEqual([]);
  // Each prefix still names something: a file that moved takes its entry with it.
  const tree = await trackedFiles();
  expect(MACOS_SOURCES.filter((path) => !tree.some((file) => file.startsWith(path)))).toEqual([]);
});

it('runs the engine suite in the macOS cell, only when the plan says so', () => {
  const suite = ciJobs.portability?.steps.find((s) => s.run?.includes('--macos-dev'));
  expect(suite?.if).toBe(
    "matrix.runner == 'macos-15' && needs.detect.outputs.macos_engine == 'true'",
  );
});

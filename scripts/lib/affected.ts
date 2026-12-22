/**
 * ONE change detector, three consumers: `bin/check --changed` locally, the CI
 * `detect` job, and `bin/dev build`. A pure function of the changed-file list —
 * no git, no fs, no process — so it is trivially testable and cannot disagree
 * with itself across those three callers. If local scoping and CI scoping drift,
 * "green locally" stops meaning anything. Guard: scripts/ci-parity.test.ts
 */

/**
 * Returned by `changedFiles()` when the base ref cannot be resolved. Declared
 * here, not in git.ts, so this module keeps its no-imports property.
 */
export const UNKNOWN_BASE = '<unknown-base>';

export type Subsystem = 'graph-lite' | 'engine' | 'analysis' | 'daemon' | 'cli' | 'plugins';

export const PORTABILITY_RUNNERS = ['macos-15', 'windows-2025'] as const;

/**
 * A source only the Windows build compiles, by its name: `socket_win.cpp`,
 * `windows_stdio.hpp`, `persistence_windows_test.cpp`, `watch/rdcw.cpp`. Guard:
 * ci-portability.test.ts holds every source a CMake file adds under `if(WIN32)`
 * against it.
 */
export const WINDOWS_SOURCE = /(?:^|[/_.-])(?:win|win32|windows|rdcw)(?=[/_.-]|$)/;

/**
 * Code that behaves differently on macOS: what `__APPLE__` selects, and the parts built on
 * what differs there (file events, sockets, ACLs, atomic replacement, inherited modes).
 * Path prefixes. Guard: ci-portability.test.ts holds every file that names `__APPLE__`, and
 * every source a CMake file adds under `if(APPLE)`, against it.
 */
export const MACOS_SOURCES = [
  'engine/include/engine/core/private_',
  'engine/include/engine/core/stdio.hpp',
  'engine/include/engine/watch/',
  'engine/src/cache/marker',
  'engine/src/cache/usage.cpp',
  'engine/src/crash/',
  'engine/src/core/owned_dir_posix.cpp',
  'engine/src/core/private_',
  'engine/src/core/stdio.cpp',
  'engine/src/core/thread_pool.cpp',
  'engine/src/daemon/service',
  'engine/src/daemon/socket',
  'engine/src/daemon/spawn',
  'engine/src/edit/file_access_posix.hpp',
  'engine/src/edit/staged_file_posix.hpp',
  'engine/src/install/command.cpp',
  'engine/src/install/config_file.hpp',
  'engine/src/runner/parent_watch',
  'engine/src/session/cache_writer.cpp',
  'engine/src/update/install_location.cpp',
  'engine/src/watch/',
  'engine/src/workspace/dir_reader',
  'graph-lite/src/mapped_file.cpp',
  'graph-lite/src/owned.hpp',
  'graph-lite/src/persistence_',
  'packaging/launchd/',
  'tests/analysis/robustness_test.cpp',
  'tests/analysis/small_stack.hpp',
  'tests/engine/crash/',
  'tests/engine/cli/cli_agent_test.cpp',
  'tests/engine/cli/serve_smoke_test.cpp',
  'tests/engine/core/owned_file_test.cpp',
  'tests/engine/core/pool_test.cpp',
  'tests/engine/core/private_dir_test.cpp',
  'tests/engine/daemon/daemon_fixture.hpp',
  'tests/engine/daemon/local_stream_test.cpp',
  'tests/engine/daemon/process.hpp',
  'tests/engine/index/marker_',
  'tests/graph-lite/persistence_permissions_test.cpp',
];

/**
 * How the C++ is built: the CMake files anywhere and the pinned third-party code. A change here
 * can break one platform's build alone.
 */
const isBuildInput = (file: string): boolean =>
  /(?:^|\/)CMakeLists\.txt$|\.cmake$/.test(file) ||
  ['CMakePresets.json', 'cmake/', 'third_party/'].some((path) => file.startsWith(path));

/**
 * Does the change need the engine's suite run on macOS? ~15 minutes of the dearest runner, on
 * every event only for a diff that names code macOS runs differently, or changes how the code
 * is built. A release runs it before it publishes, whatever changed (release.yml `macos`).
 */
export const macosEngine = (changedFiles: readonly string[]): boolean =>
  changedFiles.some(
    (file) =>
      file === UNKNOWN_BASE ||
      isBuildInput(file) ||
      (MACOS_SOURCES.some((path) => file.startsWith(path)) &&
        !WINDOWS_SOURCE.test(file) &&
        !LINUX_SOURCE.test(file)),
  );

/** A source only the Linux build compiles, beside one of macOS's own. */
const LINUX_SOURCE = /(?:^|[/_.-])(?:linux|inotify)(?=[/_.-]|$)/;

/**
 * The macOS and Windows cells a run needs. A graph-lite change keeps both, on
 * every event: its persistence layer is per-OS code behind one ABI. So does a change to
 * code macOS runs differently (macosEngine). Any other build runs the Windows engine suite
 * on main, in the merge queue and by hand — and on a pull request only when the diff names a
 * Windows source. The cell is 6-12 minutes on its own (cold Windows compile, slow process
 * start), so on every PR it alone held the required check past its 3-minute budget; a break
 * in shared code now shows on the push to main, which a release must be green on.
 */
export function portabilityRunners(
  subsystems: readonly Subsystem[],
  changedFiles: readonly string[],
  pullRequest: boolean,
): string[] {
  const [macos, windows] = PORTABILITY_RUNNERS;
  if (subsystems.includes('graph-lite')) return [macos, windows];
  if (subsystems.length === 0) return [];
  const cells: string[] = macosEngine(changedFiles) ? [macos] : [];
  if (!pullRequest || changedFiles.some((file) => WINDOWS_SOURCE.test(file))) cells.push(windows);
  return cells;
}

/** Who must be re-verified when a subsystem changes. Dependencies flow one way. */
const DEPENDENTS: Record<Subsystem, Subsystem[]> = {
  'graph-lite': ['engine', 'analysis', 'daemon', 'cli'],
  engine: ['analysis', 'daemon', 'cli'],
  analysis: ['daemon', 'cli'],
  daemon: [],
  cli: [],
  plugins: [],
};

/**
 * The scripts CI's build lanes run, with everything they import: the detector that
 * plans the lanes, the checks over a finished build, the native builds. Every
 * other script is checked whole by the guards lane, so rebuilding the C++ for it
 * proves nothing. Guard: affected.test.ts walks ci.yml and the imports.
 */
export const BUILD_LANE_SCRIPTS = [
  'scripts/asan-shard.ts',
  'scripts/ci/apt-install.sh',
  'scripts/ci/compile-objects.ts',
  'scripts/ci/handover.ts',
  'scripts/changed.ts',
  'scripts/ctest.ts',
  'scripts/dz-cutover-inventory.ts',
  'scripts/grammar-smoke.ts',
  'scripts/lib/affected.ts',
  'scripts/lib/asan-shards.ts',
  'scripts/lib/ci-plan.ts',
  'scripts/lib/cli.ts',
  'scripts/lib/cmd.ts',
  'scripts/lib/compile-commands.ts',
  'scripts/lib/ctest-cpu.ts',
  'scripts/lib/donor-runs.ts',
  'scripts/lib/dz-cutover.ts',
  'scripts/lib/gate.ts',
  'scripts/lib/git.ts',
  'scripts/lib/junit.ts',
  'scripts/lib/log.ts',
  'scripts/lib/mem-budget.ts',
  'scripts/lib/release-only.ts',
  'scripts/lib/sanitizer-commands.ts',
  'scripts/lib/scratch.ts',
  'scripts/lib/test-budget.ts',
  'scripts/lib/test-cpu.ts',
  'scripts/lib/tree-lock.ts',
  'scripts/lib/pool.ts',
  'scripts/lib/prereqs.ts',
  'scripts/lib/verified-tree.ts',
  'scripts/perf/query-growth.ts',
  'scripts/release/native-build.ts',
  'scripts/sanitizer-commands.ts',
  'scripts/test-budget.ts',
];

/**
 * A change to any of these re-verifies everything — the build itself moved. The
 * sentinel from `changedFiles()` when the base ref does not resolve is in the
 * list on purpose: an unknown diff must widen to the full gate, never narrow to
 * nothing.
 */
const FULL_GATE_PATHS = [
  UNKNOWN_BASE,
  'CMakeLists.txt',
  'CMakePresets.json',
  'cmake/',
  'tests/CMakeLists.txt',
  // Helpers any suite may include (tests/CMakeLists.txt puts them on every one's path),
  // some with per-platform code: the whole suite, on every platform.
  'tests/support/',
  '.github/workflows/ci.yml',
  // Third-party code is compiled into several subsystems (cmake/ThirdParty.cmake); a pin
  // bump is a build change of unknown reach.
  'third_party/',
  // A preload here is code Bun runs inside every script of every lane.
  'bunfig.toml',
  ...BUILD_LANE_SCRIPTS,
];

const OWNERS: Array<[string, Subsystem]> = [
  ['graph-lite/', 'graph-lite'],
  ['tests/graph-lite/', 'graph-lite'],
  ['engine/', 'engine'],
  ['tests/engine/', 'engine'],
  ['analysis/', 'analysis'],
  ['tests/analysis/', 'analysis'],
  ['daemon/', 'daemon'],
  ['cli/', 'cli'],
  ['plugins/', 'plugins'],
  ['tests/plugins/', 'plugins'],
  // Outside every subsystem, but embedded in the binary or read by a suite. Guard:
  // affected.test.ts holds every path the CMake files name against this table.
  ['docs/engine/cli.md', 'engine'],
  ['docs/plugins/schema.md', 'engine'],
  ['docs/plugins/languages.md', 'plugins'],
  ['docs/plugins/examples/', 'plugins'],
  ['packaging/agents/', 'engine'],
  ['packaging/launchd/', 'engine'],
  ['packaging/systemd/', 'engine'],
  ['packaging/minisign.pub', 'engine'],
];

export interface Affected {
  /** Subsystems to build + test, dependents included. */
  subsystems: Subsystem[];
  /** A root/build-config change: verify everything. */
  fullGate: boolean;
  /** False for a docs-only or prose-only change. Guards still run regardless. */
  buildNeeded: boolean;
}

const ALL = Object.keys(DEPENDENTS) as Subsystem[];

export function computeAffected(changedFiles: string[]): Affected {
  const fullGate = changedFiles.some((file) =>
    FULL_GATE_PATHS.some((path) => file.startsWith(path)),
  );

  const direct = new Set<Subsystem>();
  for (const file of changedFiles) {
    const owner = OWNERS.find(([prefix]) => file.startsWith(prefix));
    if (owner) direct.add(owner[1]);
  }

  const selected = new Set<Subsystem>(fullGate ? ALL : direct);
  if (!fullGate) for (const s of direct) for (const dep of DEPENDENTS[s]) selected.add(dep);

  const subsystems = ALL.filter((s) => selected.has(s));
  return { subsystems, fullGate, buildNeeded: subsystems.length > 0 };
}

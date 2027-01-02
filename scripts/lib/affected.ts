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
  'engine/src/core/environment.cpp',
  'engine/src/core/file_identity.cpp',
  'engine/src/core/mapped_file.cpp',
  'engine/src/core/owned_dir_posix.cpp',
  'engine/src/core/private_',
  'engine/src/core/stdio.cpp',
  'engine/src/core/thread_pool.cpp',
  'engine/src/daemon/descriptor_limit.cpp',
  'engine/src/daemon/service',
  'engine/src/daemon/socket',
  'engine/src/daemon/spawn',
  'engine/src/edit/file_access_posix.hpp',
  'engine/src/edit/file_names_posix.hpp',
  'engine/src/edit/process_start.hpp',
  'engine/src/edit/staged_file_posix.hpp',
  'engine/src/install/command.cpp',
  'engine/src/install/config_file.hpp',
  'engine/src/runner/parent_watch',
  'engine/src/update/install_location.cpp',
  'engine/src/watch/',
  'engine/src/workspace/dir_reader',
  'engine/src/workspace/stored_names',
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
  'tests/engine/mcp/mcp_move_fidelity_test.cpp',
  'tests/graph-lite/persistence_permissions_test.cpp',
];

/**
 * How the C++ is built: the CMake files and the pinned third-party code. A change here can break
 * one platform's build alone. Not tests/plugins/<language>/: those are samples of the language.
 */
const isBuildInput = (file: string): boolean =>
  (/(?:^|\/)CMakeLists\.txt$|\.cmake$/.test(file) && !/^tests\/plugins\/[^/]+\//.test(file)) ||
  ['CMakePresets.json', 'cmake/', 'third_party/'].some((path) => file.startsWith(path));

/** Steps of every lane that compiles, in an action of their own. */
const SHARE_OBJECTS = '.github/actions/share-objects/action.yml';

/**
 * What the macOS and Windows cells run themselves, and the scripts among those with code for one
 * system: a change to one proves itself there. Guard: ci-portability.test.ts walks the imports.
 */
export const PORTABILITY_DRIVERS = [
  SHARE_OBJECTS,
  '.github/workflows/ci.yml',
  'scripts/ci/ccache-install.sh',
  'scripts/ci/handover.ts',
  'scripts/lib/cmd.ts',
  'scripts/lib/git.ts',
  'scripts/lib/scratch.ts',
  'scripts/lib/suite-shards.ts',
  'scripts/lib/tree-lock.ts',
  'scripts/release/native-build.ts',
  'scripts/suite-shard.ts',
];

/** Code of every platform at once: how it is built, what the cells run, helpers of any suite. */
const onEverySystem = (file: string): boolean =>
  file === UNKNOWN_BASE ||
  isBuildInput(file) ||
  PORTABILITY_DRIVERS.includes(file) ||
  file.startsWith('tests/support/');

const isGraphLite = (file: string): boolean => /^(?:tests\/)?graph-lite\//.test(file);

/** A source only the Linux build compiles, beside one of macOS's own. */
const LINUX_SOURCE = /(?:^|[/_.-])(?:linux|inotify)(?=[/_.-]|$)/;

/*
 * WHAT A CHANGE ASKS OF THE OTHER TWO SYSTEMS. Asked of the files a cell can see
 * (portable-change.ts leaves out a CMakeLists.txt that only lists another source), so an
 * ordinary change asks nothing: a break in shared code shows on the push to main, which a
 * release must be green on, and a release runs the whole suite on macOS whatever changed.
 */

/** Does graph-lite have to build on its own there? Its persistence is per-OS code behind one ABI. */
export const graphLiteOffLinux = (changedFiles: readonly string[]): boolean =>
  changedFiles.some((file) => onEverySystem(file) || isGraphLite(file));

/** Does the engine's suite have to run on Windows? For graph-lite too: it is its one consumer. */
export const windowsEngine = (changedFiles: readonly string[]): boolean =>
  changedFiles.some(
    (file) => onEverySystem(file) || isGraphLite(file) || WINDOWS_SOURCE.test(file),
  );

/** Does the engine's suite have to run on macOS, the dearest runner? For code macOS runs differently. */
export const macosEngine = (changedFiles: readonly string[]): boolean =>
  changedFiles.some(
    (file) =>
      onEverySystem(file) ||
      (MACOS_SOURCES.some((path) => file.startsWith(path)) &&
        !WINDOWS_SOURCE.test(file) &&
        !LINUX_SOURCE.test(file)),
  );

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
  'scripts/binary-smoke.ts',
  'scripts/ci/apt-install.sh',
  'scripts/ci/ccache-install.sh',
  'scripts/ci/compile-objects.ts',
  'scripts/ci/handover.ts',
  'scripts/changed.ts',
  'scripts/ctest.ts',
  'scripts/dz-cutover-inventory.ts',
  'scripts/grammar-smoke.ts',
  'scripts/lib/affected.ts',
  'scripts/lib/branch-base.ts',
  'scripts/lib/build-graph.ts',
  'scripts/lib/changelog.ts',
  'scripts/lib/ci-plan.ts',
  'scripts/lib/cli.ts',
  'scripts/lib/cmake-rules.ts',
  'scripts/lib/cmd.ts',
  'scripts/lib/compile-commands.ts',
  'scripts/lib/ctest-list.ts',
  'scripts/lib/ctest-regex.ts',
  'scripts/lib/donor-runs.ts',
  'scripts/lib/dz-cutover.ts',
  'scripts/lib/gate.ts',
  'scripts/lib/git.ts',
  'scripts/lib/judged-tree.ts',
  'scripts/lib/log.ts',
  'scripts/lib/measured.ts',
  'scripts/lib/mem-budget.ts',
  'scripts/lib/release-only.ts',
  'scripts/lib/sanitizer-commands.ts',
  'scripts/lib/scratch.ts',
  'scripts/lib/shared-objects.ts',
  'scripts/lib/suite-shards.ts',
  'scripts/lib/test-batches.ts',
  'scripts/lib/test-budget.ts',
  'scripts/lib/test-cpu.ts',
  'scripts/lib/test-process.ts',
  'scripts/lib/test-run.ts',
  'scripts/lib/test-runner.ts',
  'scripts/lib/tree-lock.ts',
  'scripts/lib/pool.ts',
  'scripts/lib/portable-change.ts',
  'scripts/lib/prereqs.ts',
  'scripts/lib/presets.ts',
  'scripts/lib/verified-tree.ts',
  'scripts/lib/windows-throws.ts',
  'scripts/perf/answer-cost.ts',
  'scripts/perf/gate.ts',
  'scripts/perf/query-growth.ts',
  'scripts/qa/corpus-manifest.ts',
  'scripts/qa/corpus.ts',
  'scripts/qa/lib/paths.ts',
  'scripts/qa/lib/stats.ts',
  'scripts/qa/lib/table.ts',
  'scripts/qa/project-build.ts',
  'scripts/release/graph-lite-archive.ts',
  'scripts/release/native-build.ts',
  'scripts/sanitizer-commands.ts',
  'scripts/suite-shard.ts',
  'scripts/test-budget.ts',
];

/**
 * What plans the lanes or runs in every one: a green run that had another of these may have left
 * out a lane that this one runs, or run it otherwise (judged-tree.ts).
 */
const LANES = [
  SHARE_OBJECTS,
  '.github/workflows/ci.yml',
  // A preload here is code Bun runs inside every script of every lane.
  'bunfig.toml',
  ...BUILD_LANE_SCRIPTS,
];
/** Also what each lane starts from, whatever it builds: its Bun, and the bytes git checks out. */
export const decidesLanes = (file: string): boolean =>
  [UNKNOWN_BASE, '.bun-version', '.gitattributes', ...LANES].includes(file);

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
  // Third-party code is compiled into several subsystems (cmake/ThirdParty.cmake); a pin
  // bump is a build change of unknown reach.
  'third_party/',
  ...LANES,
];

const OWNERS: Array<[string, Subsystem]> = [
  ['graph-lite/', 'graph-lite'],
  ['tests/graph-lite/', 'graph-lite'],
  // Its bindings: the release lane runs their tests (tests/graph-lite/bindings/run.sh).
  ['bindings/', 'graph-lite'],
  ['engine/', 'engine'],
  ['tests/engine/', 'engine'],
  ['analysis/', 'analysis'],
  ['tests/analysis/', 'analysis'],
  ['daemon/', 'daemon'],
  ['cli/', 'cli'],
  ['plugins/', 'plugins'],
  ['tests/plugins/', 'plugins'],
  // Outside every subsystem, but embedded in the binary, or read by a suite or a build lane.
  // Guard: affected.test.ts holds every path the CMake files and the lanes name against this table.
  ['bindings/', 'graph-lite'],
  ['docs/engine/cli.md', 'engine'],
  ['docs/engine/dz-cutover.md', 'engine'],
  ['docs/engine/cli-json.md', 'engine'],
  ['docs/engine/config.md', 'engine'],
  ['docs/engine/stability.md', 'engine'],
  ['docs/plugins/schema.md', 'engine'],
  ['docs/plugins/languages.md', 'plugins'],
  ['docs/plugins/kinds.md', 'plugins'],
  ['docs/plugins/examples/', 'plugins'],
  ['packaging/agents/', 'engine'],
  ['packaging/launchd/', 'engine'],
  ['packaging/systemd/', 'engine'],
  ['packaging/minisign.pub', 'engine'],
  // What the release lane compares with, and on (scripts/perf/answer-cost.ts).
  ['bench/baselines/answers.json', 'cli'],
  ['tests/corpus/manifest.json', 'cli'],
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

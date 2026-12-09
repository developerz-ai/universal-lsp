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

/** Keep both portability slots for graph-lite. Windows also serves the engine. */
export function portabilityRunners(subsystems: readonly Subsystem[]): string[] {
  if (subsystems.includes('graph-lite')) return [...PORTABILITY_RUNNERS];
  return subsystems.length > 0 ? [PORTABILITY_RUNNERS[1]] : [];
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
  'bin/',
  'scripts/',
  '.clang-format',
  '.clang-tidy',
  '.github/workflows/',
  // Third-party code is compiled into several subsystems (cmake/ThirdParty.cmake); a pin
  // bump is a build change of unknown reach.
  'third_party/',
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
];

export interface Affected {
  /** Subsystems to build + test, dependents included. */
  subsystems: Subsystem[];
  /** A root/build-config change: verify everything. */
  fullGate: boolean;
  /** False for a docs-only or prose-only change. Guards still run regardless. */
  buildNeeded: boolean;
  /** CTest `-R` regex selecting the affected suites, or '' when nothing is selected. */
  ctestFilter: string;
}

const CTEST_PREFIX: Record<Subsystem, string> = {
  'graph-lite': 'graph_lite_',
  engine: 'engine_',
  analysis: 'analysis_',
  daemon: 'daemon_',
  cli: 'cli_',
  plugins: 'plugins_',
};

const ALL = Object.keys(DEPENDENTS) as Subsystem[];

/**
 * Under `scripts/`, what the build never runs: guards, dev-time QA, release and
 * perf tooling, and every script test. A change there is checked by the
 * always-steps (guards + `bun test scripts/`), so rebuilding C++ for it buys
 * nothing. The gate machinery (check.ts, lib/, format.ts, tidy.ts, ...) stays
 * full-gate: it decides what everything else runs.
 */
const SCRIPTS_OUTSIDE_THE_BUILD = [
  'scripts/lint/',
  'scripts/qa/',
  'scripts/release/',
  'scripts/perf/',
];

function widens(file: string): boolean {
  if (
    file.startsWith('scripts/') &&
    (file.endsWith('.test.ts') || SCRIPTS_OUTSIDE_THE_BUILD.some((p) => file.startsWith(p)))
  )
    return false;
  return FULL_GATE_PATHS.some((p) => file.startsWith(p));
}

export function computeAffected(changedFiles: string[]): Affected {
  const fullGate = changedFiles.some(widens);

  const direct = new Set<Subsystem>();
  for (const file of changedFiles) {
    const owner = OWNERS.find(([prefix]) => file.startsWith(prefix));
    if (owner) direct.add(owner[1]);
  }

  const selected = new Set<Subsystem>(fullGate ? ALL : direct);
  if (!fullGate) for (const s of direct) for (const dep of DEPENDENTS[s]) selected.add(dep);

  const subsystems = ALL.filter((s) => selected.has(s));
  return {
    subsystems,
    fullGate,
    buildNeeded: subsystems.length > 0,
    ctestFilter: subsystems.length ? `^(${subsystems.map((s) => CTEST_PREFIX[s]).join('|')})` : '',
  };
}

/**
 * THE GATE — one definition, two runners.
 *
 * `bin/check` runs these steps in order. CI runs the same argv strings, and
 * `scripts/ci-parity.test.ts` fails the build if a step exists in one place and
 * not the other. Drift here is the expensive kind: it teaches the agent that
 * pushing is how you find out, which is the slowest possible loop.
 *
 * Green locally ⇒ green CI. Anything else is a bug in this file.
 */
import { PINNED_CLANG_TIDY } from './prereqs.ts';

export type Scope = 'always' | 'build' | 'full';

/**
 * What the script-tests step (scripts/script-tests.ts) writes for scripts/script-test-budget.ts:
 * its JUnit report, the CPU records of its tests, and the run id both carry. Emptied by each run.
 */
export const SCRIPT_TESTS_DIR = 'build/script-tests';
/**
 * The lock (tree-lock.ts) on SCRIPT_TESTS_DIR. bin/check holds it from the script-tests step
 * through the budget that reads what it wrote, so a second run in the checkout waits instead
 * of emptying the directory under the first one; each script takes it too when run alone.
 */
export const SCRIPT_TESTS_TREE = 'script-tests';
export const SCRIPT_TESTS_REPORT = `${SCRIPT_TESTS_DIR}/report.xml`;

export interface GateStep {
  id: string;
  label: string;
  argv: string[];
  /** The build tree it writes or reads, held for as long as consecutive steps name it. */
  tree?: string;
  /**
   * always — whole-tree, runs even on a docs-only change. A guard whose subject
   *          is the repo must not be gated on a subset of the repo.
   * build  — only when the change touches something that compiles.
   * full   — the slow lane: sanitizers, the optimised build. Skipped by `--fast`, never by CI.
   */
  scope: Scope;
  /** A program the step cannot run without. Missing, the step is reported as not run. */
  tool?: { bin: string; fix: string };
  /** Never run by `bin/check`: why, and where it does run. The verdict repeats it. */
  leftOut?: string;
}

/** Why this machine does not run `step`; undefined when it does. */
export function whyNotRun(
  step: GateStep,
  which: (bin: string) => string | null = Bun.which,
): string | undefined {
  if (step.leftOut !== undefined) return `${step.label}: ${step.leftOut}`;
  if (step.tool === undefined || which(step.tool.bin) !== null) return undefined;
  return (
    `${step.label}: ${step.tool.bin} is not installed, so only CI will tell. ` +
    `Fix: ${step.tool.fix}`
  );
}

/** Runs the tests ctest lists for a preset, neighbours of one suite in one process. */
export const TESTS = ['bun', 'run', 'scripts/ctest.ts'];

export const GATE_STEPS: GateStep[] = [
  {
    id: 'dependencies',
    label: 'locked script dependencies',
    argv: ['bun', 'install', '--frozen-lockfile'],
    scope: 'always',
  },
  {
    id: 'format',
    label: 'clang-format',
    argv: ['bun', 'run', 'scripts/format.ts', '--check'],
    scope: 'always',
  },
  {
    id: 'ts-lint',
    label: 'biome (scripts/)',
    argv: ['bunx', '--no-install', 'biome', 'check', '.'],
    scope: 'always',
  },
  {
    id: 'guards',
    label: 'repo guards',
    argv: ['bun', 'run', 'scripts/lint/index.ts'],
    scope: 'always',
  },
  {
    id: 'script-tests',
    label: 'script + guard unit tests',
    // A hang limit, not a speed check: many of these start real processes, and bun's
    // default of 5 s is not enough for them with a build on every core.
    // Most of their time is waiting for those processes, so four files run at once.
    // scripts/script-tests.ts runs `bun test` with these, and writes the JUnit report and the
    // CPU of each test that the budget below reads.
    argv: [
      'bun',
      'run',
      'scripts/script-tests.ts',
      'scripts/',
      '--parallel=4',
      '--timeout',
      '60000',
    ],
    tree: SCRIPT_TESTS_TREE,
    scope: 'always',
  },
  {
    // Every gate pays for every script test (scripts/lib/script-test-budget.ts).
    id: 'script-test-budget',
    label: 'per-test CPU budget (scripts/)',
    argv: ['bun', 'run', 'scripts/script-test-budget.ts'],
    tree: SCRIPT_TESTS_TREE,
    scope: 'always',
  },
  {
    id: 'configure',
    label: 'cmake configure (dev)',
    tree: 'dev',
    argv: ['cmake', '--preset', 'dev'],
    scope: 'build',
  },
  {
    id: 'build',
    label: 'cmake build (dev)',
    tree: 'dev',
    argv: ['cmake', '--build', '--preset', 'dev'],
    scope: 'build',
  },
  {
    id: 'cutover-inventory',
    label: 'cutover CTest inventory (dev)',
    tree: 'dev',
    argv: ['bun', 'run', 'scripts/dz-cutover-inventory.ts'],
    scope: 'build',
  },
  {
    id: 'test',
    label: 'tests (dev)',
    tree: 'dev',
    argv: [...TESTS, '--preset', 'dev'],
    scope: 'build',
  },
  {
    // One slow test bounds the whole parallel suite (scripts/lib/test-budget.ts).
    id: 'test-budget',
    label: 'per-test CPU budget (dev)',
    tree: 'dev',
    argv: ['bun', 'run', 'scripts/test-budget.ts'],
    scope: 'build',
  },
  {
    // Once, six red clang-tidy shards cost what this says before the push. The checks that can
    // fail the run, on what the change reaches; an unchanged file is replayed.
    id: 'tidy',
    label: 'clang-tidy on what the change reaches',
    argv: ['bin/dev', 'tidy', '--changed', '--enforced'],
    tool: { bin: PINNED_CLANG_TIDY, fix: `sudo apt install ${PINNED_CLANG_TIDY}` },
    scope: 'full',
  },
  {
    id: 'micro',
    label: 'micro kernels the change can move (estimate)',
    argv: ['bun', 'run', 'scripts/perf/micro-estimate.ts'],
    tool: { bin: 'valgrind', fix: 'sudo apt install valgrind' },
    scope: 'full',
  },
  {
    id: 'standalone',
    label: 'graph-lite builds standalone',
    tree: 'graph-lite-standalone',
    argv: [
      'cmake',
      '-S',
      'graph-lite',
      '-B',
      'build/graph-lite-standalone',
      '-G',
      'Ninja',
      '-DCMAKE_BUILD_TYPE=Debug',
    ],
    scope: 'build',
  },
  {
    id: 'standalone-build',
    label: 'graph-lite standalone build',
    tree: 'graph-lite-standalone',
    argv: ['cmake', '--build', 'build/graph-lite-standalone'],
    scope: 'build',
  },
  {
    // Seven releases published an archive that CMake refused: what was built was the checkout.
    id: 'standalone-archive',
    label: "graph-lite's release archive builds, alone and vendored",
    argv: ['bun', 'run', 'scripts/release/graph-lite-archive.ts'],
    scope: 'full',
  },
  {
    // What an embedder builds: GCC's flow warnings at -O3, which no other tree compiles at.
    // GCC by name: with CXX=clang++ the tree would compile clean of the warnings CI fails on.
    id: 'optimised',
    label: 'cmake configure (graph-lite -O3)',
    tree: 'graph-lite-o3',
    argv: [
      'cmake',
      '-S',
      'graph-lite',
      '-B',
      'build/graph-lite-o3',
      '-G',
      'Ninja',
      '-DCMAKE_BUILD_TYPE=Release',
      '-DCMAKE_CXX_COMPILER=g++',
      '-DCMAKE_CXX_FLAGS=-Werror=null-dereference',
    ],
    scope: 'full',
    tool: { bin: 'g++', fix: 'sudo apt install g++' },
  },
  {
    id: 'optimised-build',
    label: 'graph-lite builds at -O3',
    tree: 'graph-lite-o3',
    argv: ['cmake', '--build', 'build/graph-lite-o3'],
    scope: 'full',
  },
  {
    // -Og inlines by its own rules: GCC 16 refused xxhash there and nothing built it.
    id: 'dev-lite',
    label: 'cmake configure (dev-lite)',
    tree: 'dev-lite',
    argv: ['cmake', '--preset', 'dev-lite'],
    scope: 'full',
  },
  {
    id: 'dev-lite-build',
    label: 'graph-lite builds with dev-lite',
    tree: 'dev-lite',
    argv: ['cmake', '--build', '--preset', 'dev-lite', '--target', 'graph-lite'],
    scope: 'full',
  },
  {
    // -O2-only miscompiles in vendored grammar scanners pass every -O0 suite (#95).
    // As in CI, omit debug info from the static archives, not any smoke or cost checks.
    id: 'release-configure',
    label: 'cmake configure (release)',
    tree: 'release',
    argv: ['cmake', '--preset', 'release', '-DULSP_DEBUG_INFO=OFF'],
    scope: 'full',
  },
  {
    id: 'release-build',
    label: 'cmake build (release)',
    tree: 'release',
    argv: ['cmake', '--build', '--preset', 'release'],
    scope: 'full',
  },
  {
    id: 'release-smoke',
    label: 'release build indexes every plugin sample',
    tree: 'release',
    argv: ['bun', 'run', 'scripts/grammar-smoke.ts'],
    scope: 'full',
  },
  {
    // The suite runs on the dev build. release.yml asks the same of every binary it ships.
    id: 'release-questions',
    label: 'release build answers and serves MCP',
    tree: 'release',
    argv: ['bun', 'run', 'scripts/binary-smoke.ts'],
    scope: 'full',
  },
  {
    // #150 made `ulsp symbol` 30 times slower on a large repository with every check green.
    id: 'query-cost',
    label: 'query cost per indexed file (release)',
    tree: 'release',
    argv: ['bun', 'run', 'scripts/perf/query-growth.ts'],
    scope: 'full',
  },
  {
    // `ulsp impact` became 31% slower in 1.5, and the pin on its time had room for it.
    id: 'answer-cost',
    label: 'cost of three answers on ripgrep (release)',
    tree: 'release',
    argv: ['bun', 'run', 'scripts/perf/answer-cost.ts'],
    scope: 'full',
  },
  {
    id: 'asan-configure',
    label: 'cmake configure (asan)',
    tree: 'asan',
    argv: ['cmake', '--preset', 'asan'],
    scope: 'full',
  },
  {
    // What the compiler receives, not CMake text: clang, no -fno-sanitize group
    // holding `function`, every grammar scanner force-including its prototype (#121).
    id: 'asan-commands',
    label: 'asan compile commands keep -fsanitize=function',
    tree: 'asan',
    argv: ['bun', 'run', 'scripts/sanitizer-commands.ts'],
    scope: 'full',
  },
  {
    id: 'asan-build',
    label: 'cmake build (asan)',
    tree: 'asan',
    argv: ['cmake', '--build', '--preset', 'asan'],
    scope: 'full',
  },
  {
    id: 'asan-test',
    label: 'tests under ASan + UBSan',
    tree: 'asan',
    argv: [...TESTS, '--preset', 'asan'],
    scope: 'full',
  },
];

export const stepCommand = (step: GateStep) => step.argv.join(' ');

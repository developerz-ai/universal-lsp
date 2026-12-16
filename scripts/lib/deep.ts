/**
 * THE DEEP RUN: `bin/check --deep`, the step before a release. What is too slow for the
 * gate and needs no macOS or Windows machine runs here, on the releaser's own cores.
 * GitHub runs none of it, and nothing on GitHub runs on a schedule
 * (scripts/workflow-triggers.test.ts).
 *
 * Cheapest first, so a missing tool or a wrong answer shows before an hour of fuzzing.
 * Guard: deep.test.ts holds the steps against the corpus manifest, the fuzz targets the
 * build defines and the `concurrency` label.
 */
import type { GateStep } from './gate.ts';

/** The Rust toolchain rust-analyzer reads for the ripgrep row: its std is in the index. */
export const SCIP_RUST_TOOLCHAIN = '1.100.1';
/** Seconds each libFuzzer target runs; the targets run side by side, one per core. */
export const FUZZ_SECONDS = 1800;
export const SOAK_MINUTES = 10;
/** The manifest rows flagged `deep`. */
export const SMOKE_REPOS = ['fastapi', 'ripgrep'];
/** The manifest rows that pin a SCIP indexer, one per language. */
export const SCIP_REPOS = ['fastapi', 'ripgrep', 'hono', 'rack', 'chi', 'javapoet', 'fmt'];

/** `argv` against the release binary: the numbers that matter are the shipped build's. */
const onRelease = (...argv: string[]) => ['env', 'ULSP_BIN=build/release/ulsp', ...argv];

export const DEEP_STEPS: GateStep[] = [
  {
    id: 'deep-tools',
    label: 'tools the SCIP indexers need',
    argv: ['bun', 'run', 'scripts/deep-tools.ts'],
    scope: 'full',
  },
  {
    id: 'deep-corpus',
    label: 'fetch the pinned corpus (sha256-checked)',
    argv: ['bin/qa', 'corpus', 'fetch', ...new Set([...SMOKE_REPOS, ...SCIP_REPOS])],
    scope: 'full',
  },
  {
    id: 'deep-configure',
    label: 'cmake configure (release)',
    tree: 'release',
    argv: ['cmake', '--preset', 'release'],
    scope: 'full',
  },
  {
    id: 'deep-build',
    label: 'cmake build ulsp (release)',
    tree: 'release',
    argv: ['cmake', '--build', '--preset', 'release', '--target', 'ulsp'],
    scope: 'full',
  },
  {
    id: 'deep-smoke',
    label: 'corpus smoke',
    tree: 'release',
    argv: onRelease('bin/qa', 'smoke', ...SMOKE_REPOS),
    scope: 'full',
  },
  ...SCIP_REPOS.map(
    (repo): GateStep => ({
      id: `deep-scip-${repo}`,
      label: `SCIP ground truth (${repo})`,
      tree: 'release',
      argv: [
        ...onRelease(`RUSTUP_TOOLCHAIN=${SCIP_RUST_TOOLCHAIN}`, 'bin/qa', 'scip', repo),
        // rust-analyzer runs the build scripts of ripgrep and of the crates its lockfile
        // pins: the same code `cargo install ripgrep` would run here.
        ...(repo === 'ripgrep' ? ['--allow-project-build'] : []),
      ],
      scope: 'full',
    }),
  ),
  {
    id: 'deep-soak',
    label: `soak (${SOAK_MINUTES} min)`,
    tree: 'release',
    argv: onRelease('bin/qa', 'soak', String(SOAK_MINUTES), '--repo', 'universal-lsp'),
    scope: 'full',
  },
  {
    id: 'deep-tsan-configure',
    label: 'cmake configure (tsan)',
    tree: 'tsan',
    argv: ['cmake', '--preset', 'tsan'],
    scope: 'full',
  },
  {
    id: 'deep-tsan-build',
    label: 'cmake build (tsan)',
    tree: 'tsan',
    argv: ['cmake', '--build', '--preset', 'tsan'],
    scope: 'full',
  },
  {
    // TSan cannot share a build with ASan, so the gate has no lane for it.
    id: 'deep-tsan',
    label: 'the concurrency suites under ThreadSanitizer',
    tree: 'tsan',
    argv: ['ctest', '--preset', 'tsan', '-L', 'concurrency'],
    scope: 'full',
  },
  {
    // Takes the fuzz tree's lock itself.
    id: 'deep-fuzz',
    label: `every libFuzzer target, ${FUZZ_SECONDS / 60} min each`,
    argv: ['bin/dev', 'fuzz', 'all', String(FUZZ_SECONDS)],
    scope: 'full',
  },
];

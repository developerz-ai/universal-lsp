/**
 * THE DEEP RUN: what is too slow for the gate and needs no macOS or Windows machine.
 * .github/workflows/deep.yml runs it before a release, a job for each group, and release.yml signs
 * nothing without a green one; `bin/check --deep` runs all of it on one machine, for hours.
 *
 * The workflow names no group: scripts/release/deep-plan.ts hands it deepJobs(). In order of cost,
 * so that `bin/check --deep` meets a missing tool or a wrong answer before an hour of fuzzing.
 * Guard: deep.test.ts holds the steps against the corpus manifest, the fuzz targets the
 * build defines and the `concurrency` label; scripts/deep-workflow.test.ts the workflow.
 */
import { type GateStep, TESTS } from './gate.ts';

/** Seconds each libFuzzer target runs; the targets run side by side, one per core. */
export const FUZZ_SECONDS = 1800;
/** No part of the targets is more than a runner has cores for: it then takes FUZZ_SECONDS. */
export const FUZZ_PARTS = 3;
/** Two runners take 20 minutes each for what one does in 45, beside its build. */
export const RANDOM_SAVES_PARTS = 2;
export const SOAK_MINUTES = 30;
export const SHUFFLES = 3;
/** The manifest rows flagged `deep`. */
export const SMOKE_REPOS = ['fastapi', 'ripgrep'];
/** Of tests/corpus/pulls.json: small ones, each with something that joins its files by no name. */
export const PULLED = ['rack', 'gin', 'phoenix', 'tokio'];
/** The manifest rows that pin a SCIP indexer, one per language. */
export const SCIP_REPOS = ['fastapi', 'ripgrep', 'hono', 'rack', 'chi', 'javapoet', 'fmt'];

/** The suite of random edits (tests/analysis/random_saves_test.cpp), which scripts/random-saves.ts runs. */
export const RANDOM_SAVES = 'analysis_random_saves_test';

/** The oldest GCC that CONTRIBUTING.md promises. CI compiles with a newer one, and with clang. */
export const OLDEST_GCC = 13;
const oldestGcc = {
  groups: ['oldest-gcc'] as DeepGroup[],
  tree: `gcc${OLDEST_GCC}`,
  tool: { bin: `g++-${OLDEST_GCC}`, fix: `sudo apt install g++-${OLDEST_GCC}` },
  scope: 'full' as const,
};

const RUST_LEFT_OUT =
  "rust-analyzer runs the build scripts and macros of ripgrep and its crates, a stranger's " +
  'programs, so not on your machine. .github/workflows/rust-truth.yml runs it at the engine ' +
  'tag, and release.yml waits for it';

/** What a runner needs before a group's first step; `bin/check --deep` leaves it to its machine. */
interface Runner {
  title: string;
  /** What compiles where the steps name no compiler. */
  cc: 'gcc' | 'clang';
  /** The tree it configures as ci.yml's lane does, and the cache of that lane: its objects. */
  starts?: { preset: 'release' | 'dev'; cache: string };
  /** Ubuntu's, beside what every build needs. */
  packages?: string;
}

const RELEASE = { cc: 'gcc', starts: { preset: 'release', cache: 'release' } } as const;
const DEV = { cc: 'clang', starts: { preset: 'dev', cache: 'dev-clang' } } as const;

/** A job of deep.yml each, or one for each part of its last step. */
export const DEEP_GROUPS = {
  answers: { title: 'Answers on real code', ...RELEASE },
  scip: { title: 'SCIP ground truth', ...RELEASE },
  'oldest-gcc': { title: `GCC ${OLDEST_GCC}`, cc: 'gcc', packages: `g++-${OLDEST_GCC}` },
  soak: { title: 'Soak', ...RELEASE, packages: 'gdb' }, // reads the live heap
  tsan: { title: 'ThreadSanitizer', cc: 'clang' },
  shuffle: { title: 'Shuffled tests', ...DEV },
  'random-saves': { title: 'Random saves', ...DEV },
  fuzz: { title: 'Fuzzing', cc: 'clang' },
} satisfies Record<string, Runner>;
export type DeepGroup = keyof typeof DEEP_GROUPS;

export interface DeepStep extends GateStep {
  /** Who needs it. A build or a download that several do runs once here, and in each of their jobs. */
  groups: DeepGroup[];
  /** Into how many jobs of the workflow it goes: `--part <index>/<parts>` behind its command. */
  parts?: number;
}

/** `argv` against the release binary: the numbers that matter are the shipped build's. */
const onRelease = (...argv: string[]) => ['env', 'ULSP_BIN=build/release/ulsp', ...argv];

export const DEEP_STEPS: DeepStep[] = [
  {
    id: 'deep-tools',
    groups: ['scip'],
    label: 'tools the SCIP indexers need',
    argv: ['bun', 'run', 'scripts/deep-tools.ts'],
    scope: 'full',
  },
  {
    id: 'deep-corpus',
    groups: ['answers', 'scip'],
    label: 'fetch the pinned corpus (sha256-checked)',
    argv: ['bin/qa', 'corpus', 'fetch', ...new Set([...SMOKE_REPOS, ...SCIP_REPOS])],
    scope: 'full',
  },
  {
    id: 'deep-configure',
    groups: ['answers', 'scip', 'soak'],
    label: 'cmake configure (release)',
    tree: 'release',
    argv: ['cmake', '--preset', 'release'],
    scope: 'full',
  },
  {
    id: 'deep-build',
    groups: ['answers', 'scip', 'soak'],
    label: 'cmake build ulsp (release)',
    tree: 'release',
    argv: ['cmake', '--build', '--preset', 'release', '--target', 'ulsp'],
    scope: 'full',
  },
  {
    id: 'deep-smoke',
    groups: ['answers'],
    label: 'corpus smoke',
    tree: 'release',
    argv: onRelease('bin/qa', 'smoke', ...SMOKE_REPOS),
    scope: 'full',
  },
  {
    id: 'deep-typing',
    groups: ['answers'],
    label: 'half-typed code of every language',
    tree: 'release',
    argv: onRelease('bin/qa', 'typing', '--changes', '60'),
    scope: 'full',
  },
  {
    id: 'deep-python-names',
    groups: ['answers'],
    label: 'what Python says a name means',
    tree: 'release',
    argv: onRelease('bin/qa', 'python-names', '5000'),
    scope: 'full',
  },
  {
    id: 'deep-pull',
    groups: ['answers'],
    label: 'an index after a pull',
    tree: 'release',
    argv: onRelease('bin/qa', 'pull', ...PULLED),
    scope: 'full',
  },
  ...SCIP_REPOS.map(
    (repo): DeepStep => ({
      id: `deep-scip-${repo}`,
      groups: ['scip'],
      label: `SCIP ground truth (${repo})`,
      tree: 'release',
      argv: onRelease('bin/qa', 'scip', repo),
      scope: 'full',
      ...(repo === 'ripgrep' && { leftOut: RUST_LEFT_OUT }),
    }),
  ),
  {
    // Optimized: its flow warnings are errors here, and see through what it inlines.
    id: 'deep-oldest-gcc-configure',
    label: `cmake configure (release, GCC ${OLDEST_GCC})`,
    argv: [
      ...['cmake', '--preset', 'release', '-B', `build/gcc${OLDEST_GCC}`],
      `-DCMAKE_C_COMPILER=gcc-${OLDEST_GCC}`,
      `-DCMAKE_CXX_COMPILER=g++-${OLDEST_GCC}`,
    ],
    ...oldestGcc,
  },
  {
    id: 'deep-oldest-gcc-build',
    label: `cmake build ulsp (release, GCC ${OLDEST_GCC})`,
    argv: ['cmake', '--build', `build/gcc${OLDEST_GCC}`, '--target', 'ulsp'],
    ...oldestGcc,
  },
  {
    id: 'deep-oldest-gcc-smoke',
    label: `index, question and serve with it (GCC ${OLDEST_GCC})`,
    argv: ['bun', 'run', 'scripts/binary-smoke.ts', `build/gcc${OLDEST_GCC}/ulsp`],
    ...oldestGcc,
  },
  {
    id: 'deep-soak',
    groups: ['soak'],
    label: `soak (${SOAK_MINUTES} min)`,
    tree: 'release',
    argv: onRelease('bin/qa', 'soak', String(SOAK_MINUTES), '--repo', 'universal-lsp'),
    scope: 'full',
  },
  {
    id: 'deep-tsan-configure',
    groups: ['tsan'],
    label: 'cmake configure (tsan)',
    tree: 'tsan',
    argv: ['cmake', '--preset', 'tsan'],
    scope: 'full',
  },
  {
    id: 'deep-tsan-build',
    groups: ['tsan'],
    label: 'cmake build (tsan)',
    tree: 'tsan',
    argv: ['cmake', '--build', '--preset', 'tsan'],
    scope: 'full',
  },
  {
    // TSan cannot share a build with ASan, so the gate has no lane for it.
    id: 'deep-tsan',
    groups: ['tsan'],
    label: 'the concurrency suites under ThreadSanitizer',
    tree: 'tsan',
    argv: [...TESTS, '--preset', 'tsan', '-L', 'concurrency'],
    scope: 'full',
  },
  {
    id: 'deep-dev-configure',
    groups: ['shuffle', 'random-saves'],
    label: 'cmake configure (dev)',
    tree: 'dev',
    argv: ['cmake', '--preset', 'dev'],
    scope: 'full',
  },
  {
    id: 'deep-dev-build',
    groups: ['shuffle'],
    label: 'cmake build (dev)',
    tree: 'dev',
    argv: ['cmake', '--build', '--preset', 'dev'],
    scope: 'full',
  },
  {
    // The gate runs neighbours of a suite in one process: proof that no test leans on another.
    id: 'deep-shuffle',
    groups: ['shuffle'],
    label: `every suite in one process, its tests in ${SHUFFLES} other orders`,
    tree: 'dev',
    argv: [...TESTS, '--preset', 'dev', '--shuffle', String(SHUFFLES)],
    scope: 'full',
  },
  {
    id: 'deep-random-saves-build',
    groups: ['random-saves'],
    label: 'cmake build of the random saves (dev)',
    tree: 'dev',
    argv: ['cmake', '--build', '--preset', 'dev', '--target', RANDOM_SAVES],
    scope: 'full',
  },
  {
    // The suite has a dozen seeds: those that found something were never among them.
    id: 'deep-random-saves',
    groups: ['random-saves'],
    parts: RANDOM_SAVES_PARTS,
    label: 'an index updated in place against a fresh one, from many more seeds',
    tree: 'dev',
    argv: ['bun', 'run', 'scripts/random-saves.ts'],
    scope: 'full',
  },
  {
    // Takes the fuzz tree's lock itself.
    id: 'deep-fuzz',
    groups: ['fuzz'],
    label: `every libFuzzer target, ${FUZZ_SECONDS / 60} min each`,
    argv: ['bin/dev', 'fuzz', 'all', String(FUZZ_SECONDS)],
    parts: FUZZ_PARTS,
    scope: 'full',
  },
];

/** One job of deep.yml, as its matrix reads it: no field is ever absent there. */
export interface DeepJob {
  /** What `bin/check --deep --group` takes: a group, or `<group>-<index>` for a part of it. */
  group: string;
  title: string;
  cc: string;
  preset: string;
  cache: string;
  packages: string;
}

const partsOf = (group: DeepGroup) =>
  DEEP_STEPS.find((step) => step.groups.includes(group) && step.parts)?.parts;

/** Every job of the deep run: each group once, or once for each of its parts. */
export function deepJobs(): DeepJob[] {
  return (Object.keys(DEEP_GROUPS) as DeepGroup[]).flatMap((group) => {
    const { title, cc, starts, packages = '' }: Runner = DEEP_GROUPS[group];
    const job = { cc, preset: starts?.preset ?? '', cache: starts?.cache ?? '', packages };
    const parts = partsOf(group);
    if (parts === undefined) return [{ group, title, ...job }];
    return Array.from({ length: parts }, (_, i) => ({
      group: `${group}-${i + 1}`,
      title: `${title} ${i + 1}/${parts}`,
      ...job,
    }));
  });
}

/** The steps of the job named `group`; undefined when the deep run has none of the name. */
export function stepsOfJob(group: string): GateStep[] | undefined {
  if (!deepJobs().some((job) => job.group === group)) return undefined;
  const [, whole = group, index] = /^(.*)-(\d+)$/.exec(group) ?? [];
  return DEEP_STEPS.filter((step) => step.groups.includes(whole as DeepGroup)).map((step) =>
    step.parts === undefined
      ? step
      : { ...step, argv: [...step.argv, '--part', `${index}/${step.parts}`] },
  );
}

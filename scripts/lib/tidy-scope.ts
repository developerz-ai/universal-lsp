/**
 * Which files clang-tidy has to look at for a given change. One selection, two
 * callers: the CI `static` job on a pull request and `bin/dev tidy --changed`.
 * A pure function of the changed-file list and the file listing — no git, no fs.
 *
 * FAILS CLOSED, in two widening steps. Under-selection is the dangerous
 * direction: a skipped file reports nothing, and nothing is what clean looks like.
 *
 *   everything   the base is unknown, something every clang-tidy run reads
 *                changed (REACHES_EVERYTHING: build config, .clang-tidy,
 *                vendored code, this driver, the job that installs the binary),
 *                or a file no subsystem owns changed that is neither a
 *                translation unit nor inert (a header, `.inl`, `.def`, generator
 *                input).
 *   a subsystem  anything but a translation unit changed inside a subsystem: a
 *   + dependents header, public or private, or a non-C++ file. The one-way
 *                dependency graph in affected.ts bounds the reach. A linted
 *                file no subsystem owns rides along: nothing bounds what it
 *                includes.
 *
 * Only a changed translation unit narrows to itself: nothing includes one. And
 * only an INERT path selects nothing: repo automation, docs, agent config. That
 * list is closed — a path nobody classified still runs everything.
 *
 * Deliberately NO include scan. Who includes a header is a question for the
 * preprocessor — a macro alias, a comment inside the directive, a line splice,
 * a computed `__has_include` all hide the name from a text search, and each
 * miss is a file silently not linted. File contents are never read here, so no
 * spelling of an include can narrow the selection.
 */
import { computeAffected, UNKNOWN_BASE } from './affected.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';

/** The build tree clang-tidy takes its compile flags from. */
export const TIDY_BUILD_DIR = 'build/dev';
/** Where its database is rewritten for clang-tidy, without precompiled headers (tidy-db.ts). */
export const TIDY_DB_DIR = `${TIDY_BUILD_DIR}/tidy-db`;

/** The one kind of file nothing includes. */
const TRANSLATION_UNIT = /\.(?:cpp|cc|c)$/;
/**
 * scripts/tidy.ts and everything it imports. A change here can change which
 * files are linted or how, so it proves itself on every file. Guard:
 * tidy-scope.test.ts walks the imports and fails when this list falls behind.
 */
export const TIDY_DRIVER = [
  'scripts/tidy.ts',
  'scripts/lib/affected.ts',
  'scripts/lib/cli.ts',
  'scripts/lib/cmake-rules.ts',
  'scripts/lib/cmd.ts',
  'scripts/lib/compile-commands.ts',
  'scripts/lib/dev-database.ts',
  'scripts/lib/git.ts',
  'scripts/lib/log.ts',
  'scripts/lib/mem-budget.ts',
  'scripts/lib/pool.ts',
  'scripts/lib/prereqs.ts',
  'scripts/lib/repo-paths.ts',
  'scripts/lib/scratch.ts',
  'scripts/lib/file-changed.ts',
  'scripts/lib/tidy-cache.ts',
  'scripts/lib/tidy-db.ts',
  'scripts/lib/tidy-gcc.ts',
  'scripts/lib/tidy-scope.ts',
];
/**
 * What every clang-tidy process reads, whatever file it lints: the compile
 * flags, the check list, vendored headers, the driver, and the workflow that
 * installs the binary and invokes the driver. Path prefixes.
 */
const REACHES_EVERYTHING = [
  UNKNOWN_BASE,
  'CMakeLists.txt',
  'CMakePresets.json',
  'cmake/',
  '.clang-tidy',
  'third_party/',
  '.github/workflows/ci.yml',
  // A preload here is code Bun runs inside the driver, from any path.
  'bunfig.toml',
  ...TIDY_DRIVER,
];
/**
 * Paths no compiler and no clang-tidy process reads: prose, repo automation
 * (nothing under scripts/ or bin/ is run by the build — the driver, which is,
 * is matched first), the other workflows, benches and evals (TypeScript and data),
 * packages and images, agent and editor config, the Bun toolchain.
 * Everything else no subsystem owns runs the full set: any extension (`.inl`,
 * `.def`, a generator's input) can be included. Guard: tidy-scope.test.ts lists what of this
 * repository does, so a folder nobody named here fails a test and does not lint everything.
 */
const INERT = new RegExp(
  [
    '^(?:docs|scripts|bin|bench|evals|docker|packages|assets|tests/(?:corpus|qa))/',
    '^packaging/(?:homebrew|mcp|nfpm|scoop|winget)/',
    '^\\.(?:github|claude|devcontainer|vscode|dz)/',
    '\\.(?:md|rst)$',
    '(?:^|/)(?:LICENSE|NOTICE|COPYING)[^/]*$',
    '^(?:package|biome|release-please-config|\\.release-please-manifest|\\.mcp)\\.json$',
    '^(?:bun\\.lock|llms\\.txt|\\.bun-version|\\.clangd|\\.coderabbit\\.yaml)$',
    '^\\.(?:dockerignore|editorconfig|env\\.example)$',
  ].join('|'),
);
const vendored = (path: string) => path.includes('third_party/');
/**
 * graph-lite/include/graph-lite/*.hpp are fragments of graph-lite.hpp: they
 * #error when included alone, and HeaderFilterRegex lints them through it.
 */
const hppFragment = (path: string) => /^graph-lite\/include\/graph-lite\/.*\.hpp$/.test(path);

/** What clang-tidy lints: the C++ the project owns — no tests, nothing vendored, no fragments. */
export const lintSources = (paths: string[]) =>
  paths
    .filter(
      (p) =>
        /\.(?:cpp|h|hpp)$/.test(p) && !p.startsWith('tests/') && !vendored(p) && !hppFragment(p),
    )
    .sort();

export interface TidyScope {
  /** True when the whole lint set was selected because the change could reach anything. */
  full: boolean;
  /** Repo-relative files to lint, sorted. */
  files: string[];
  /** Why this selection — printed by the driver, so a log explains itself. */
  reason: string;
}

export interface TidyScopeInput {
  /** Repo-relative changed paths, as `changedFiles()` returns them. */
  changed: string[];
  /** Every file in the working tree, repo-relative. Paths only — never contents. */
  files: string[];
}

/**
 * Inside a subsystem. computeAffected() answers "every subsystem" for a
 * full-gate path, which is the build's question, not ownership.
 */
const owned = (file: string) => {
  const { fullGate, subsystems } = computeAffected([file]);
  return !fullGate && subsystems.length > 0;
};

export function tidyScope({ changed, files: tree }: TidyScopeInput): TidyScope {
  const all = lintSources(tree);

  const trigger =
    changed.find((file) => REACHES_EVERYTHING.some((prefix) => file.startsWith(prefix))) ??
    changed.find((file) => !TRANSLATION_UNIT.test(file) && !INERT.test(file) && !owned(file));
  if (trigger !== undefined) {
    return { full: true, files: all, reason: `${trigger} changed: its reach is unknown` };
  }

  // A doc a suite reads belongs to a subsystem for the build, never for a compiler.
  const wide = changed.filter(
    (file) => !TRANSLATION_UNIT.test(file) && !INERT.test(file) && owned(file),
  );
  const subsystems = computeAffected(wide).subsystems;

  const reached = (file: string) =>
    !owned(file) || subsystems.some((s) => file.startsWith(`${s}/`));
  const files = all.filter(
    (file) => changed.includes(file) || (subsystems.length > 0 && reached(file)),
  );
  const widened = subsystems.length ? `, widened to ${subsystems.join(', ')}` : '';
  return {
    full: false,
    files,
    reason: `${changed.length} changed file(s)${widened}`,
  };
}

/** One slice of a run split across CI jobs: `index` of `count`, 1-based. */
export interface Shard {
  index: number;
  count: number;
}

/**
 * Measured seconds of CI runner time per file (one clang-tidy process, four at
 * a time on a 4-core runner), from scripts/lib/tidy-costs.json. Recorded from
 * the logs of runs by scripts/tidy-costs.ts. Costs only BALANCE the shards: every
 * file is linted whatever its cost, and a file the table does not know costs
 * the table's median.
 */
export type TidyCosts = Record<string, number>;

/** The table, checked where it enters: a bad cost would silently unbalance every shard. */
export function parseTidyCosts(json: unknown, source: string): TidyCosts {
  if (typeof json !== 'object' || json === null || Array.isArray(json)) {
    throw new Error(`${source}: expected an object of file -> seconds. Fix: scripts/tidy-costs.ts`);
  }
  const entries = Object.entries(json);
  const bad = entries.find(([, secs]) => typeof secs !== 'number' || !(secs > 0));
  if (entries.length === 0 || bad !== undefined) {
    throw new Error(
      `${source}: ${bad ? `'${bad[0]}' costs ${JSON.stringify(bad[1])}` : 'no entries'}; ` +
        'every cost is positive seconds. Fix: regenerate it with scripts/tidy-costs.ts',
    );
  }
  return Object.fromEntries(entries) as TidyCosts;
}

const ANSI_COLOUR = new RegExp(`${String.fromCharCode(27)}\\[[0-9;]*m`, 'g');

/**
 * The per-file costs a tidy run's output records: the `✔  <file> <secs>s` (or
 * `✖`) line scripts/tidy.ts prints as each file finishes. Reads a CI log as
 * well — job/step/timestamp prefixes and colour codes are ignored. A file seen
 * in several runs costs their mean: one run's timing swings ±20% with the
 * runner it landed on, and a table from a single run balanced shards 25% apart.
 */
export function parseTidyLog(log: string): TidyCosts {
  const seen = new Map<string, number[]>();
  for (const line of log.replace(ANSI_COLOUR, '').split('\n')) {
    const match = /[✔✖]\s+(\S+\.(?:cpp|cc|c|h|hpp)) (\d+(?:\.\d+)?)s\s*$/.exec(line);
    if (!match) continue;
    const file = match[1] as string;
    seen.set(file, [...(seen.get(file) ?? []), Math.max(0.1, Number(match[2]))]);
  }
  const mean = (secs: number[]) => secs.reduce((sum, s) => sum + s, 0) / secs.length;
  return Object.fromEntries(
    [...seen].map(([file, secs]) => [file, Math.round(mean(secs) * 10) / 10]),
  );
}

/**
 * Summed per-file seconds one shard is planned to hold: ~5 minutes of a 4-core runner's wall
 * time with `--enforced` (~0.23 s of wall per second of cost), beside ~45 s of setup: as long
 * as the shortest ASan shard, so fewer of them would not end the run sooner. A full run needs
 * more shards than CI has room for beside its other lanes (`tidyMost` in ci-plan.ts).
 */
const SHARD_BUDGET_SECONDS = 1300;

/**
 * `seen`, and of `files` it does not have, what `known` has. No run lints everything: one
 * replays what an earlier one proved. What is kept is scaled to the runners of `seen`, by the
 * median of the files in both.
 */
export function refreshedCosts(
  known: TidyCosts,
  seen: TidyCosts,
  files: readonly string[],
): TidyCosts {
  const ratios = Object.entries(seen)
    .flatMap(([file, secs]) => (known[file] === undefined ? [] : [secs / known[file]]))
    .sort((a, b) => a - b);
  const speed = ratios[ratios.length >> 1] ?? 1;
  const costs: TidyCosts = {};
  for (const file of [...files].sort()) {
    const kept = known[file] === undefined ? undefined : known[file] * speed;
    const cost = seen[file] ?? kept;
    if (cost !== undefined) costs[file] = Math.max(0.1, Math.round(cost * 10) / 10);
  }
  return costs;
}

/** What replaying a cached verdict costs: a few hashes. */
const REPLAY_SECONDS = 0.1;

/**
 * The table for one run: a file that is expected to be replayed from the cache costs next to
 * nothing. `stale` is the rest, undefined when nothing is known about the cache. Both the
 * plan and every shard must be given the same list, or their splits disagree.
 */
export function runCosts(
  files: readonly string[],
  costs: TidyCosts,
  stale: readonly string[] | undefined,
): TidyCosts {
  const cost = costOf(costs);
  const lint = stale === undefined ? undefined : new Set(stale);
  return Object.fromEntries(
    files.map((file) => [file, (lint?.has(file) ?? true) ? cost(file) : REPLAY_SECONDS]),
  );
}

/** Each file's cost; an unmeasured file costs the median measured one. */
function costOf(costs: TidyCosts): (file: string) => number {
  const sorted = Object.values(costs).sort((a, b) => a - b);
  const median = sorted[Math.floor(sorted.length / 2)] ?? 1;
  return (file) => costs[file] ?? median;
}

/** As many sources one push may leave to compile and still be told `narrow`. */
export const NARROW_SOURCES = 40;

/**
 * How much of the C++ a push has to compile, from the files whose clang-tidy verdict no earlier
 * push of the pull request, nor main, can replay: a verdict and an object are made from the
 * same bytes. It splits the suites (ci-plan.ts); a wrong guess costs minutes, never a test.
 */
export const reachOf = (stale: readonly string[]): 'narrow' | 'wide' =>
  stale.filter((file) => file.endsWith('.cpp')).length > NARROW_SOURCES ? 'wide' : 'narrow';

/**
 * How many CI jobs a selection is split across, as the `--shard` values of the
 * job matrix: enough that none holds more than the budget, never more than `most` or
 * than there are files. Nothing to lint is an empty matrix: no job starts.
 */
export function planShards(files: string[], costs: TidyCosts, most: number): string[] {
  const cost = costOf(costs);
  const total = files.reduce((sum, file) => sum + cost(file), 0);
  const count = Math.min(most, files.length, Math.ceil(total / SHARD_BUDGET_SECONDS));
  return Array.from({ length: count }, (_, i) => `${i + 1}/${count}`);
}

/**
 * The files one shard lints. Heaviest first, each into the lightest shard so far
 * (longest-processing-time first), so the slowest shard — the one the run waits
 * for — is as light as the costs allow. Ties break by name: the plan and every
 * shard compute the same split from the same inputs, whatever order they arrive
 * in, so every file lands in exactly one shard.
 */
export function shardFiles(files: string[], { index, count }: Shard, costs: TidyCosts): string[] {
  const cost = costOf(costs);
  const order = [...files].sort((a, b) => cost(b) - cost(a) || (a < b ? -1 : a > b ? 1 : 0));
  const loads = new Array<number>(count).fill(0);
  const mine: string[] = [];
  for (const file of order) {
    const lightest = loads.indexOf(Math.min(...loads));
    loads[lightest] = (loads[lightest] as number) + cost(file);
    if (lightest === index - 1) mine.push(file);
  }
  return mine.sort();
}

/**
 * The one clang-tidy command line. `extra` goes straight to clang-tidy, after the
 * file: an `extra` holding `--` turns what follows into compiler flags. A file
 * named `@x.cpp` or `-x.cpp` would be read as a response file or a flag, so it
 * is anchored with `./`.
 */
export const tidyArgv = (file: string, extra: string[]) => [
  PINNED_CLANG_TIDY,
  '-p',
  TIDY_DB_DIR,
  /^[@-]/.test(file) ? `./${file}` : file,
  ...extra,
];

/**
 * The argument that leaves only the checks whose findings fail a run. `.clang-tidy` enables
 * whole groups (`misc-*`) and makes errors of some (`WarningsAsErrors`); the others print
 * warnings that nothing reads, for a third of the time (measured: 105 s of CPU against 75 for
 * hierarchy.cpp, 80 against 55 for trace.cpp). CI's verdict is the same without them; a run
 * by hand keeps them. A check enabled by its own name, outside a group, is refused: this
 * would have to know it.
 */
export function enforcedChecks(config: string): string {
  const groups = (text: string | undefined) =>
    (text ?? '')
      .split(',')
      .map((check) => check.trim())
      .filter((check) => check !== '' && !check.startsWith('-'));
  // `Checks: >` folds the indented lines under it into one.
  const enabled = groups(/^Checks: >\n((?: {2}.*\n)+)/m.exec(config)?.[1]?.replaceAll('\n', ' '));
  const errors = groups(/^WarningsAsErrors: "([^"]*)"/m.exec(config)?.[1]);
  const odd = [...enabled, ...errors].filter((check) => !/^[a-z-]+-\*$/.test(check));
  const unknown = errors.filter((check) => !enabled.includes(check));
  if (enabled.length === 0 || errors.length === 0 || odd.length > 0 || unknown.length > 0) {
    throw new TidyUsageError(
      `.clang-tidy: cannot tell the enforced checks (enabled [${enabled.join(', ')}], errors ` +
        `[${errors.join(', ')}]). Fix: enforcedChecks in scripts/lib/tidy-scope.ts`,
    );
  }
  const advisory = enabled.filter((check) => !errors.includes(check));
  return `--checks=${advisory.map((check) => `-${check}`).join(',')}`;
}

export class TidyUsageError extends Error {
  constructor(problem: string) {
    super(
      `${problem}\nusage: bun run scripts/tidy.ts [--changed | --all | --files <paths>] [--shard I/N | --plan] [--enforced] [-j N] [-- <clang-tidy args>]`,
    );
    this.name = 'TidyUsageError';
  }
}

export interface TidyArgs {
  mode: '--changed' | '--all' | '--files';
  /** What `--files` names, as it was typed. */
  files?: string[];
  jobs: number;
  /** Lint only this slice of the selection. */
  shard?: Shard;
  /** Lint nothing: report the selection and the shards CI should split it across. */
  plan: boolean;
  /** Only the checks whose findings fail the run. */
  enforced?: true;
  /** Everything after `--`, handed to each clang-tidy process. */
  extra: string[];
}

/** One process per file means these would all write the same files at once. */
const SHARED_WRITE = /^--?(?:fix|fix-errors|fix-notes|export-fixes)(?:=|$)/;

/** The driver's command line. No scope flag means `--changed`. */
export function parseTidyArgs(argv: string[], cores: number): TidyArgs {
  const split = argv.indexOf('--');
  const own = split === -1 ? argv : argv.slice(0, split);
  const extra = split === -1 ? [] : argv.slice(split + 1);

  let mode: TidyArgs['mode'] | undefined;
  let jobs = cores;
  let shard: Shard | undefined;
  let plan = false;
  let enforced = false;
  const files: string[] = [];
  for (let i = 0; i < own.length; i += 1) {
    const arg = own[i] as string;
    if (arg === '--changed' || arg === '--all' || arg === '--files') {
      if (mode !== undefined && mode !== arg) {
        throw new TidyUsageError(`${mode} and ${arg} are exclusive`);
      }
      mode = arg;
    } else if (mode === '--files' && !arg.startsWith('-')) {
      files.push(arg);
    } else if (arg === '-j') {
      i += 1;
      jobs = Number(own[i]);
      if (!Number.isInteger(jobs) || jobs < 1) {
        throw new TidyUsageError(`-j needs a positive integer, got '${own[i]}'`);
      }
    } else if (arg === '--shard') {
      i += 1;
      const [, index, count] = /^(\d+)\/(\d+)$/.exec(own[i] ?? '')?.map(Number) ?? [];
      if (index === undefined || count === undefined || index < 1 || index > count) {
        throw new TidyUsageError(`--shard needs I/N with 1 <= I <= N, got '${own[i]}'`);
      }
      shard = { index, count };
    } else if (arg === '--plan') {
      plan = true;
    } else if (arg === '--enforced') {
      enforced = true;
    } else {
      throw new TidyUsageError(`unknown argument '${arg}'`);
    }
  }

  if (plan && shard !== undefined) {
    throw new TidyUsageError('--plan and --shard are exclusive');
  }
  if (mode === '--files' && (files.length === 0 || plan || shard !== undefined)) {
    throw new TidyUsageError('--files needs at least one path, and no --plan or --shard');
  }
  const response = extra.find((arg) => arg.startsWith('@'));
  if (response !== undefined) {
    throw new TidyUsageError(
      `${response} is a response file: its contents cannot be checked for flags that write ` +
        'shared files. Fix: pass the arguments themselves after --.',
    );
  }
  const shared = extra.find((arg) => SHARED_WRITE.test(arg));
  if (shared !== undefined) {
    throw new TidyUsageError(
      `${shared} cannot run here: every parallel clang-tidy process would write the same ` +
        `files. Fix: run ${PINNED_CLANG_TIDY} -p ${TIDY_BUILD_DIR} ${shared} <file> yourself.`,
    );
  }
  return {
    mode: mode ?? '--changed',
    ...(files.length > 0 && { files }),
    jobs,
    ...(shard && { shard }),
    plan,
    ...(enforced && { enforced }),
    extra,
  };
}

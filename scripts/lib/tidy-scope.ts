/**
 * Which files clang-tidy has to look at for a given change. One selection, two
 * callers: the CI `static` job on a pull request and `bin/dev tidy --changed`.
 * A pure function of the changed-file list and the file listing — no git, no fs.
 *
 * FAILS CLOSED, in two widening steps. Under-selection is the dangerous
 * direction: a skipped file reports nothing, and nothing is what clean looks like.
 *
 *   everything   the base is unknown, computeAffected() calls it a full-gate
 *                change (build config, .clang-tidy, tooling, vendored code), or
 *                a file no subsystem owns changed that is neither a translation
 *                unit nor prose (a header, `.inl`, `.def`, generator input).
 *   a subsystem  anything but a translation unit changed inside a subsystem: a
 *   + dependents header, public or private, or a non-C++ file. The one-way
 *                dependency graph in affected.ts bounds the reach. A linted
 *                file no subsystem owns rides along: nothing bounds what it
 *                includes.
 *
 * Only a changed translation unit narrows to itself: nothing includes one.
 *
 * Deliberately NO include scan. Who includes a header is a question for the
 * preprocessor — a macro alias, a comment inside the directive, a line splice,
 * a computed `__has_include` all hide the name from a text search, and each
 * miss is a file silently not linted. File contents are never read here, so no
 * spelling of an include can narrow the selection.
 */
import { computeAffected } from './affected.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';

/** The build tree whose compile_commands.json clang-tidy reads. */
export const TIDY_BUILD_DIR = 'build/dev';

/** The one kind of file nothing includes. */
const TRANSLATION_UNIT = /\.(?:cpp|cc|c)$/;
/**
 * Text no compiler reads. Everything else no subsystem owns runs the full set:
 * any extension (`.inl`, `.def`, a generator's input) can be included.
 */
const PROSE = /(?:^docs\/|\.(?:md|rst)$|(?:^|\/)(?:LICENSE|NOTICE|COPYING)[^/]*$)/;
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

export function tidyScope({ changed, files: tree }: TidyScopeInput): TidyScope {
  const all = lintSources(tree);

  const trigger =
    changed.find((file) => computeAffected([file]).fullGate) ??
    changed.find(
      (file) =>
        !TRANSLATION_UNIT.test(file) &&
        !PROSE.test(file) &&
        computeAffected([file]).subsystems.length === 0,
    );
  if (trigger !== undefined) {
    return { full: true, files: all, reason: `${trigger} changed: its reach is unknown` };
  }

  const wide = changed.filter((file) => !TRANSLATION_UNIT.test(file));
  const subsystems = computeAffected(wide).subsystems;

  const reached = (file: string) => {
    const owners = computeAffected([file]).subsystems;
    return owners.length === 0 || subsystems.some((s) => file.startsWith(`${s}/`));
  };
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

/**
 * The one clang-tidy command line. `extra` goes straight to clang-tidy, after the
 * file: an `extra` holding `--` turns what follows into compiler flags. A file
 * named `@x.cpp` or `-x.cpp` would be read as a response file or a flag, so it
 * is anchored with `./`.
 */
export const tidyArgv = (file: string, extra: string[]) => [
  PINNED_CLANG_TIDY,
  '-p',
  TIDY_BUILD_DIR,
  /^[@-]/.test(file) ? `./${file}` : file,
  ...extra,
];

export class TidyUsageError extends Error {
  constructor(problem: string) {
    super(
      `${problem}\nusage: bun run scripts/tidy.ts [--changed | --all] [-j N] [-- <clang-tidy args>]`,
    );
    this.name = 'TidyUsageError';
  }
}

export interface TidyArgs {
  mode: '--changed' | '--all';
  jobs: number;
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
  for (let i = 0; i < own.length; i += 1) {
    const arg = own[i] as string;
    if (arg === '--changed' || arg === '--all') {
      if (mode !== undefined && mode !== arg) {
        throw new TidyUsageError('--changed and --all are exclusive');
      }
      mode = arg;
    } else if (arg === '-j') {
      i += 1;
      jobs = Number(own[i]);
      if (!Number.isInteger(jobs) || jobs < 1) {
        throw new TidyUsageError(`-j needs a positive integer, got '${own[i]}'`);
      }
    } else {
      throw new TidyUsageError(`unknown argument '${arg}'`);
    }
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
  return { mode: mode ?? '--changed', jobs, extra };
}

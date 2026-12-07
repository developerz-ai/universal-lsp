/**
 * Which files clang-tidy has to look at for a given change. One selection, two
 * callers: the CI `static` job on a pull request and `bin/dev tidy --changed`.
 * A pure function of the changed-file list and the source texts — no git, no fs.
 *
 * FAILS CLOSED, in three widening steps. Under-selection is the dangerous
 * direction: a skipped file reports nothing, and nothing is what clean looks like.
 *
 *   everything   the base is unknown, or computeAffected() calls it a full-gate
 *                change (build config, .clang-tidy, tooling, vendored code).
 *   a subsystem  a public header (under include/) or a non-C++ file inside a
 *   + dependents subsystem changed. An include scan cannot see through a
 *                generated header, a macro or a compile flag; the one-way
 *                dependency graph in affected.ts bounds the reach instead.
 *   mentioners   a private header changed: every file whose text contains its
 *                file name, transitively — plus every file with an `include`
 *                that is not followed by a literal target, since a macro can
 *                assemble any name. Deliberately not an `#include` parser: a
 *                comment inside the directive, a line splice, a macro that
 *                expands to the name all defeat one, and each miss is a file
 *                silently not linted. A name in a comment over-selects.
 */
import { posix } from 'node:path';

import { computeAffected } from './affected.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';

/** The build tree whose compile_commands.json clang-tidy reads. */
export const TIDY_BUILD_DIR = 'build/dev';

const CXX = /\.(?:cpp|cc|c|h|hpp)$/;
const HEADER = /\.(?:h|hpp)$/;
const vendored = (path: string) => path.includes('third_party/');

/** Files the include scan reads: the project's C and C++, tests included. */
export const isScanned = (path: string) => CXX.test(path) && !vendored(path);

/** What clang-tidy lints: the C++ the project owns — no tests, nothing vendored. */
export const lintSources = (paths: string[]) =>
  paths.filter((p) => /\.(?:cpp|h|hpp)$/.test(p) && !p.startsWith('tests/') && !vendored(p)).sort();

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
  /** Every scanned file (see `isScanned`) → its text. */
  sources: Record<string, string>;
}

/**
 * The word `include` (or `include_next`, `import`) with no literal target right
 * after it: `#include HEADER(store)`, a comment before the target, and prose. The
 * target could be any header, so such a file reaches every one of them. A
 * computed `__has_include` probe counts too: a header appearing flips its branch.
 */
const COMPUTED_INCLUDE =
  /\b(?:(?:include|include_next|import)\b(?!\s*["<])|__has_include(?:_next)?\b\s*\((?!\s*["<]))/;

/** `headers` plus every scanned file that mentions one of them, transitively. */
function mentioners(headers: string[], sources: Record<string, string>): Set<string> {
  // A backslash-newline may split a name or a keyword in two; the preprocessor
  // joins it first, and clang and gcc do so with blanks after the backslash too.
  const texts = Object.entries(sources).map(
    ([file, text]) => [file, text.replace(/\\[ \t]*\r?\n/g, '')] as const,
  );
  const reached = new Set(headers);
  const frontier = [...headers];
  for (let header = frontier.pop(); header !== undefined; header = frontier.pop()) {
    const name = posix.basename(header);
    for (const [file, text] of texts) {
      if (reached.has(file) || !(text.includes(name) || COMPUTED_INCLUDE.test(text))) continue;
      reached.add(file);
      frontier.push(file);
    }
  }
  return reached;
}

export function tidyScope({ changed, sources }: TidyScopeInput): TidyScope {
  const all = lintSources(Object.keys(sources));

  const trigger = changed.find((file) => computeAffected([file]).fullGate);
  if (trigger !== undefined) {
    return { full: true, files: all, reason: `${trigger} changed: its reach is unknown` };
  }

  const wide = changed.filter((f) => !isScanned(f) || (HEADER.test(f) && f.includes('/include/')));
  const subsystems = computeAffected(wide).subsystems;
  const privateHeaders = changed.filter((f) => HEADER.test(f) && !wide.includes(f));

  const selected = new Set([...changed, ...mentioners(privateHeaders, sources)]);
  const files = all.filter(
    (file) => selected.has(file) || subsystems.some((s) => file.startsWith(`${s}/`)),
  );
  const widened = subsystems.length ? `, widened to ${subsystems.join(', ')}` : '';
  return {
    full: false,
    files,
    reason: `${changed.length} changed file(s)${widened}`,
  };
}

/**
 * The one clang-tidy command line. `extra` goes straight to clang-tidy. A file
 * named `@x.cpp` or `-x.cpp` would be read as a response file or a flag, so it
 * is anchored with `./`.
 */
export const tidyArgv = (file: string, extra: string[]) => [
  PINNED_CLANG_TIDY,
  '-p',
  TIDY_BUILD_DIR,
  ...extra,
  /^[@-]/.test(file) ? `./${file}` : file,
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

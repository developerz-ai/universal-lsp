/**
 * Which files clang-tidy has to look at for a given change. One selection, two
 * callers: the CI `static` job on a pull request and `bin/dev tidy --changed`.
 * A pure function of the changed-file list and an include scan — no git, no fs.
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
 *   includers    a private header changed: every file that includes it,
 *                transitively. Matching is by path suffix, so two headers with
 *                one name over-select rather than miss.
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

/** The `#include` targets of a source text, quoted and angled alike. */
export function parseIncludes(text: string): string[] {
  return [...text.matchAll(/^[ \t]*#[ \t]*include[ \t]*["<]([^">]+)[">]/gm)].map(
    (m) => m[1] as string,
  );
}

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
  /** Every scanned file (see `isScanned`) → the include strings it carries. */
  includes: Record<string, string[]>;
}

/** Does `include`, written inside `from`, name the file at `header`? */
const names = (include: string, from: string, header: string) =>
  header === include ||
  header.endsWith(`/${include}`) ||
  posix.normalize(posix.join(posix.dirname(from), include)) === header;

/** `headers` plus every scanned file that reaches one of them through includes. */
function includers(headers: string[], includes: Record<string, string[]>): Set<string> {
  const reached = new Set(headers);
  const frontier = [...headers];
  for (let header = frontier.pop(); header !== undefined; header = frontier.pop()) {
    for (const [file, list] of Object.entries(includes)) {
      if (reached.has(file) || !list.some((include) => names(include, file, header))) continue;
      reached.add(file);
      frontier.push(file);
    }
  }
  return reached;
}

export function tidyScope({ changed, includes }: TidyScopeInput): TidyScope {
  const all = lintSources(Object.keys(includes));

  const trigger = changed.find((file) => computeAffected([file]).fullGate);
  if (trigger !== undefined) {
    return { full: true, files: all, reason: `${trigger} changed: its reach is unknown` };
  }

  const wide = changed.filter((f) => !isScanned(f) || (HEADER.test(f) && f.includes('/include/')));
  const subsystems = computeAffected(wide).subsystems;
  const privateHeaders = changed.filter((f) => HEADER.test(f) && !wide.includes(f));

  const selected = new Set([...changed, ...includers(privateHeaders, includes)]);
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

/** The one clang-tidy command line. `extra` goes straight to clang-tidy. */
export const tidyArgv = (file: string, extra: string[]) => [
  PINNED_CLANG_TIDY,
  '-p',
  TIDY_BUILD_DIR,
  ...extra,
  file,
];

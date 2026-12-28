/**
 * `bin/check --files <paths>` is the after-every-edit tier: it has to answer
 * in seconds (docs/standards/dev-loop.md §Speed budgets). The whole-tree
 * clang-format pass and the whole `bun test scripts/` cost minutes on a busy
 * box, so this tier narrows these steps to the given files:
 *
 *   format        only the given C/C++ sources (dropped when there are none)
 *   ts-lint       only the given files biome reads (dropped when there are none)
 *   script-tests  the given tests, the sibling test of a given script, and
 *                 every script test whose source names a given file — a
 *                 workflow, a doc, a manifest it reads (dropped when none)
 *   script-test-budget  judges the tests that ran (dropped with script-tests)
 *
 * The repo guards stay whole-tree: their subject is the repo.
 *
 * `bin/check --changed` (narrowToChange) formats and lints the changed files: the others are
 * as main has them. It runs every script test, as CI and the full gate do, but for a change to
 * the product alone, where those that read the product are enough: they are most of what the
 * tier costs, and a C++ slice cannot move the others.
 */

import { isAbsolute, relative, resolve, sep } from 'node:path';
import { BASELINE as SCIP_BASELINE } from '../qa/scip-score.ts';

import { TRIAGE_DIR } from '../qa/triage.ts';
import { CUTOVER_DOC, cutoverRows, referencesIn } from './dz-cutover.ts';
import type { GateStep } from './gate.ts';

export class NarrowError extends Error {}

/**
 * Paths as the caller typed them (`./x`, relative to the directory `bin/check`
 * was run from, or absolute) as repo-relative paths. bin/check runs from the
 * checkout root, so an unnormalized `./engine/x.cpp` matched no subsystem and
 * no formatted directory, and its checks were skipped without a word.
 */
export function repoPaths(given: string[], root: string, cwd: string): string[] {
  return given.map((p) => {
    const rel = relative(root, resolve(cwd, p));
    if (rel === '' || rel.startsWith('..') || isAbsolute(rel))
      throw new NarrowError(`${p} is outside the checkout ${root}. Fix: pass paths inside it.`);
    return rel.split(sep).join('/');
  });
}

const CXX = /\.(?:c|cc|cpp|h|hpp)$/;
/** What biome.json's formatter and linter take. */
export const BIOME = /\.(?:[cm]?[jt]sx?|jsonc?|css|graphql|html|ya?ml|md)$/;
const FORMATTED_DIRS = /^(?:graph-lite|engine|analysis|daemon|cli|tests|plugins)\//;

/** Script tests that cover `files`, sorted. `tests`: test path → its source text. */
export function scriptTestsFor(
  files: string[],
  tests: Map<string, string>,
  cutoverDoc = '',
): string[] {
  const cutoverPaths = new Set([
    CUTOVER_DOC,
    ...[...cutoverRows(cutoverDoc)].flatMap(([item, text]) =>
      referencesIn(item, text).map(({ path }) => path),
    ),
  ]);
  const picked = new Set<string>();
  for (const file of files) {
    if (file === SCIP_BASELINE) picked.add('scripts/qa/scip.test.ts');
    if (tests.has(file)) picked.add(file);
    if (/^\.github\/workflows\/[^/]+\.ya?ml$/.test(file)) picked.add('scripts/ci-parity.test.ts');
    if (cutoverPaths.has(file)) picked.add('scripts/dz-cutover.test.ts');
    if (file.startsWith(`${TRIAGE_DIR}/`)) picked.add('scripts/qa/triage.test.ts');
    const sibling = file.replace(/\.ts$/, '.test.ts');
    if (file.startsWith('scripts/') && tests.has(sibling)) picked.add(sibling);
    const base = file.split('/').at(-1) ?? file;
    for (const [test, source] of tests) {
      if (source.includes(file) || (file.startsWith('scripts/') && source.includes(`/${base}'`)))
        picked.add(test);
    }
  }
  return [...picked].sort();
}

export function narrowToFiles(
  steps: GateStep[],
  files: string[],
  tests: Map<string, string>,
  cutoverDoc: string,
  gone: ReadonlySet<string> = new Set(),
): GateStep[] {
  const out: GateStep[] = [];
  for (const s of steps) {
    if (s.scope !== 'always') continue;
    if (s.id === 'format') {
      const sources = files.filter((f) => CXX.test(f) && FORMATTED_DIRS.test(f));
      if (files.includes('.clang-format')) out.push(s);
      else if (sources.length > 0) out.push({ ...s, argv: [...s.argv, ...sources] });
    } else if (s.id === 'ts-lint') {
      const sources = files.filter((f) => BIOME.test(f) && !gone.has(f));
      if (files.includes('biome.json')) out.push(s);
      else if (sources.length > 0)
        // What biome.json leaves out is not an error here; a file that is not there would be.
        out.push({ ...s, argv: [...s.argv.slice(0, -1), '--no-errors-on-unmatched', ...sources] });
    } else if (s.id === 'script-tests') {
      const picked = scriptTestsFor(files, tests, cutoverDoc);
      if (picked.length > 0)
        out.push({ ...s, argv: s.argv.flatMap((arg) => (arg === 'scripts/' ? picked : [arg])) });
    } else if (s.id === 'script-test-budget') {
      // It reads the report script-tests writes: with none run, it would judge a stale one.
      if (out.some((o) => o.id === 'script-tests')) out.push(s);
    } else out.push(s);
  }
  return out;
}

/** C, C++, Lua and queries: what the product is made of, and its tests. */
const PRODUCT =
  /^(?:graph-lite|engine|analysis|daemon|cli|plugins|tests)\/.*\.(?:c|cc|cpp|h|hpp|lua|scm)$/;

/**
 * The script tests that look through the product's sources. Guard: narrow.test.ts finds each
 * test that greps the tree, globs tests/ or lists a directory of the product, and asks for it here.
 */
export const READS_PRODUCT = [
  'scripts/ci-portability.test.ts',
  'scripts/dz-cutover.test.ts',
  'scripts/lib/test-targets.test.ts',
  'scripts/perf/micro.test.ts',
  'scripts/project-build.test.ts',
  'scripts/public-tree.test.ts',
  'scripts/qa/evals/offline.test.ts',
  'scripts/readme.test.ts',
  'scripts/release/npm.test.ts',
  'scripts/release/platforms.test.ts',
  'scripts/shared-entry.test.ts',
];

/** The steps of `bin/check --changed` for `changed`, never empty and never `UNKNOWN_BASE`. */
export function narrowToChange(
  steps: GateStep[],
  changed: string[],
  tests: Map<string, string>,
  cutoverDoc: string,
  gone: ReadonlySet<string> = new Set(),
): GateStep[] {
  const product = changed.every((file) => PRODUCT.test(file));
  const always = narrowToFiles(steps, changed, tests, cutoverDoc, gone).filter(
    ({ id }) => !id.startsWith('script-test'),
  );
  const own = [
    ...new Set([...scriptTestsFor(changed, tests, cutoverDoc), ...READS_PRODUCT]),
  ].sort();
  const scripts = steps
    .filter(({ id }) => id.startsWith('script-test'))
    .map((s) =>
      product ? { ...s, argv: s.argv.flatMap((arg) => (arg === 'scripts/' ? own : [arg])) } : s,
    );
  return [...always, ...scripts, ...steps.filter(({ scope }) => scope !== 'always')];
}

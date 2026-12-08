/**
 * `bin/check --files <paths>` is the after-every-edit tier: it has to answer
 * in seconds (docs/standards/dev-loop.md §Speed budgets). The whole-tree
 * clang-format pass and the whole `bun test scripts/` cost minutes on a busy
 * box, so this tier narrows those two steps to the given files:
 *
 *   format        only the given C/C++ sources (dropped when there are none)
 *   script-tests  the given tests, the sibling test of a given script, and
 *                 every script test whose source names a given file — a
 *                 workflow, a doc, a manifest it reads (dropped when none)
 *
 * The other always-steps (biome, the repo guards) stay whole-tree: they take
 * about a second and their subject is the repo. `--changed` and the full gate
 * run every step unnarrowed, as CI does.
 */
import type { GateStep } from './gate.ts';

const CXX = /\.(?:c|cc|cpp|h|hpp)$/;
const FORMATTED_DIRS = /^(?:graph-lite|engine|analysis|daemon|cli|tests|plugins)\//;

/** Script tests that cover `files`, sorted. `tests`: test path → its source text. */
export function scriptTestsFor(files: string[], tests: Map<string, string>): string[] {
  const picked = new Set<string>();
  for (const file of files) {
    if (tests.has(file)) picked.add(file);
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
): GateStep[] {
  const out: GateStep[] = [];
  for (const s of steps) {
    if (s.id === 'format') {
      const sources = files.filter((f) => CXX.test(f) && FORMATTED_DIRS.test(f));
      if (sources.length > 0) out.push({ ...s, argv: [...s.argv, ...sources] });
    } else if (s.id === 'script-tests') {
      const picked = scriptTestsFor(files, tests);
      if (picked.length > 0) out.push({ ...s, argv: ['bun', 'test', ...picked] });
    } else out.push(s);
  }
  return out;
}

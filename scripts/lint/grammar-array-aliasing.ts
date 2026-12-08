/**
 * While any vendored grammar ships the old tree-sitter `array.h`, both grammar
 * targets in cmake/Grammars.cmake must be compiled -fno-strict-aliasing.
 *
 * WHY THIS IS MECHANICAL: the old header's macros cast `Array(T) *` to `Array *`
 * and write `contents` through the cast — a strict-aliasing violation. GCC -O2
 * then keeps a stale `contents` across the realloc in `array_push`, and the
 * scanner writes into freed memory (#95: the Haskell scanner, release builds
 * only; the -O0 dev and asan suites stayed green). Nothing in a diff that drops
 * the flag, or vendors one more old header after the flag is gone, looks wrong.
 *
 * Scanned: every `tree_sitter/array.h` under third_party/grammars/, and the two
 * `target_compile_options` calls in cmake/Grammars.cmake.
 */
import { existsSync } from 'node:fs';
import { join } from 'node:path';

import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

export const name = 'grammar-array-aliasing';
export const describe =
  'grammars with the old aliasing array.h are built -fno-strict-aliasing (parser + scanner)';

const GRAMMARS = 'third_party/grammars';
const CMAKE = 'cmake/Grammars.cmake';
/** The cast only the old header contains; the fixed one passes the fields instead. */
const OLD_CAST = '(Array *)';
const FLAG = '-fno-strict-aliasing';
/** CMake target name → what it compiles. */
const TARGETS = { 'ts_grammar_${id}': 'parser.c', 'ts_grammar_${id}_scanner': 'scanner.c' };

function hasFlag(cmake: string, target: string): boolean {
  const code = cmake.replace(/#.*$/gm, '');
  const calls = code.matchAll(/target_compile_options\(\s*(\S+)\s([^)]*)\)/g);
  return [...calls].some(([, t, options]) => t === target && options?.includes(FLAG));
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  if (!existsSync(join(root, GRAMMARS))) return [];

  const old: string[] = [];
  for await (const rel of new Glob('**/tree_sitter/array.h').scan({ cwd: join(root, GRAMMARS) })) {
    const text = await Bun.file(join(root, GRAMMARS, rel)).text();
    if (text.includes(OLD_CAST)) old.push(`${GRAMMARS}/${rel}`);
  }
  if (old.length === 0) return [];
  old.sort();

  const cmake = await Bun.file(join(root, CMAKE)).text();
  return Object.entries(TARGETS)
    .filter(([target]) => !hasFlag(cmake, target))
    .map(([target, source]) => ({
      file: CMAKE,
      line: 1,
      message:
        `target_compile_options(${target} …) lacks ${FLAG}, but ${old.length} vendored ` +
        `array.h still cast through \`${OLD_CAST}\` (first: ${old[0]}) — GCC -O2 miscompiles ` +
        `${source} into a use-after-realloc (#95). Restore the flag on that target, or re-pin ` +
        'every listed grammar to a release with the fixed array.h. ' +
        'Guard: scripts/lint/grammar-array-aliasing.ts',
    }));
}

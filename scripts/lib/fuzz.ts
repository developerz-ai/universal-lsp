/** The libFuzzer targets the build defines, read from the CMake files that define them. */
import { readFileSync } from 'node:fs';

import { REPO_ROOT } from './git.ts';

const DEFINED_IN = [
  'tests/engine/fuzz/CMakeLists.txt',
  'tests/analysis/CMakeLists.txt',
  'tests/graph-lite/fuzz/CMakeLists.txt',
];

export class FuzzTargetsError extends Error {}

/** Named one by one, or in a `foreach(target fuzz_a fuzz_b)` loop. Sorted. */
export function fuzzTargetsIn(cmake: string): string[] {
  return [
    ...[...cmake.matchAll(/^\s*add_executable\((fuzz_\w+)/gm)].map((m) => m[1] ?? ''),
    ...[...cmake.matchAll(/^\s*foreach\(target ((?:fuzz_\w+\s+)*fuzz_\w+\s*)\)/gm)].flatMap((m) =>
      (m[1] ?? '').trim().split(/\s+/),
    ),
  ].sort();
}

export function fuzzTargets(root = REPO_ROOT): string[] {
  return DEFINED_IN.flatMap((file) => {
    const found = fuzzTargetsIn(readFileSync(`${root}/${file}`, 'utf8'));
    if (found.length === 0)
      throw new FuzzTargetsError(
        `${file} defines no fuzz target. Fix: DEFINED_IN in scripts/lib/fuzz.ts`,
      );
    return found;
  }).sort();
}

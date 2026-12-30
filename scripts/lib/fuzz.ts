/** The libFuzzer targets the build defines, read from the CMake files that define them, and how one runs. */
import { existsSync, mkdirSync, readFileSync, statSync } from 'node:fs';
import { Glob } from 'bun';

import { REPO_ROOT } from './git.ts';
import { fail } from './log.ts';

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

/** `all` of them, those of one part of the tree (`graph-lite`), or the one of that name; else none. */
export function fuzzTargets(of = 'all', root = REPO_ROOT): string[] {
  return DEFINED_IN.flatMap((file) => {
    const found = fuzzTargetsIn(readFileSync(`${root}/${file}`, 'utf8'));
    if (found.length === 0)
      throw new FuzzTargetsError(
        `${file} defines no fuzz target. Fix: DEFINED_IN in scripts/lib/fuzz.ts`,
      );
    const whole = of === 'all' || file.startsWith(`tests/${of}/`);
    return whole ? found : found.filter((target) => target === of);
  }).sort();
}

/** The command that fuzzes one built target, from every checked-in seed and its own finds. */
export function fuzzArgv(target: string, secs: string): string[] {
  const built = new Glob(`build/fuzz/tests/**/${target}`).scanSync({ cwd: REPO_ROOT });
  const binary = [...built].find((path) => (statSync(`${REPO_ROOT}/${path}`).mode & 0o100) !== 0);
  if (binary === undefined) {
    fail(`built no executable named ${target} under build/fuzz/tests`);
    process.exit(1);
  }
  for (const dir of [`tmp/fuzz/${target}`, 'tmp/fuzz/crashes'])
    mkdirSync(`${REPO_ROOT}/${dir}`, { recursive: true });
  const seeds = ['engine', 'graph-lite', 'analysis']
    .map((part) => `tests/${part}/fuzz/corpus/${target}`)
    .filter((dir) => existsSync(`${REPO_ROOT}/${dir}`));
  const limits = [`-max_total_time=${secs}`, '-close_fd_mask=2'];
  return [binary, ...limits, '-artifact_prefix=tmp/fuzz/crashes/', `tmp/fuzz/${target}`, ...seeds];
}

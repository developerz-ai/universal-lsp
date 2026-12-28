/** The libFuzzer targets the build defines, read from the CMake files that define them. */
import { readFileSync } from 'node:fs';

import { REPO_ROOT } from './git.ts';

const DEFINED_IN = [
  'tests/engine/fuzz/CMakeLists.txt',
  'tests/analysis/CMakeLists.txt',
  'tests/graph-lite/fuzz/CMakeLists.txt',
];

export class FuzzTargetsError extends Error {}

/** Hide comments and delimiters inside quoted or escaped arguments. */
function* commandLines(cmake: string): Generator<string> {
  let bracketEquals: number | undefined;
  let quoted = false;
  for (const raw of cmake.split(/[\r\n\u2028\u2029]/)) {
    const parts: string[] = [];
    let start = 0;
    for (let i = 0; i < raw.length; ) {
      const ch = raw[i++];
      if (bracketEquals !== undefined) {
        if (ch === ']') {
          const equalsStart = i;
          while (raw[i] === '=') i++;
          // Leave a nonmatching final ']' available as the next candidate.
          if (i - equalsStart === bracketEquals && raw[i] === ']') {
            bracketEquals = undefined;
            i++;
          }
        }
        start = i;
      } else if (ch === '#' && !quoted) {
        parts.push(raw.slice(start, i - 1), ' ');
        if (raw[i] !== '[') {
          start = raw.length;
          break;
        }
        const equalsStart = ++i;
        while (raw[i] === '=') i++;
        if (raw[i] !== '[') {
          start = raw.length;
          break;
        }
        bracketEquals = i - equalsStart;
        start = ++i;
      } else if (ch === '"' || ch === '\\') {
        if (!quoted) parts.push(raw.slice(start, i - 1), ch);
        if (ch === '"') quoted = !quoted;
        else if (i < raw.length) i++;
        start = i;
      }
    }
    if (!quoted) parts.push(raw.slice(start));
    yield parts.join('');
  }
}

/** Named one by one, or in a `foreach(target fuzz_a fuzz_b)` loop. Sorted. */
export function fuzzTargetsIn(cmake: string): string[] {
  const found: string[] = [];
  const executable = 'add_executable(';
  const foreach = 'foreach(target';
  const isTarget = /^fuzz_\w+$/;
  let pending: string[] | undefined;
  let pendingExecutable: string | undefined;
  let depth = 0;

  // Comment handling and command parsing each move forward over disjoint spans.
  // Recovery drops pending names without retrying input, so discovery is linear before sorting.
  for (const raw of commandLines(cmake)) {
    const line = raw.trimStart();
    const startsExecutable = line.startsWith(executable);
    const startsLoop = /^foreach\(target(?=\s|$)/.test(line);
    let args = line;
    if (startsExecutable) {
      pending = undefined;
      args = line.slice(executable.length);
      const name = /^[^\s)]+/.exec(args)?.[0];
      pendingExecutable = name && isTarget.test(name) ? name : undefined;
      depth = 1;
    } else if (startsLoop) {
      pendingExecutable = undefined;
      pending = [];
      args = line.slice(foreach.length);
    }

    if (pendingExecutable !== undefined) {
      for (const [paren] of args.matchAll(/[()]/g)) {
        depth += paren === '(' ? 1 : -1;
        if (depth === 0) {
          found.push(pendingExecutable);
          pendingExecutable = undefined;
          break;
        }
      }
      continue;
    }

    if (!pending) continue;

    for (const [token] of args.matchAll(/\)|[^\s)]+/g)) {
      if (token === ')') {
        for (const name of pending) found.push(name);
      } else if (isTarget.test(token)) {
        pending.push(token);
        continue;
      }
      pending = undefined;
      break;
    }
  }
  return found.sort();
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

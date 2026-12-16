/**
 * Every scanned file stays under 500 lines, tests included: there is no
 * separate, looser ceiling for test files. Not style: a 200-line file is one read with full
 * context, a 2000-line file is chunked reads and lost context — the agent pays
 * that on every visit. Split by responsibility (SRP), don't raise the ceiling.
 * The ceiling counts physical lines, including blanks and comments: a helper
 * moved to its own file must be deleted from the caller, not duplicated.
 * Splitting a long file by responsibility also applies to tests: when a suite
 * grows past the ceiling, move one coherent family of cases (and only its
 * helpers) into a sibling *_test.cpp, register that file in CMake beside the
 * original, and delete the moved cases from the caller. Do not trim cases,
 * shorten assertions, or raise the ceiling to get the guard quiet.
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

const LIMIT = 500;
// Keep in sync with the 500-line rule (no test exception) in docs/standards/code-style.md.
const SCAN = '**/*.{cpp,h,hpp,c,lua,ts}';
/**
 * Vendored code is someone else's file layout — a generated grammar `parser.c` is
 * megabytes by design. `third_party/` at the root or under a subsystem
 * (graph-lite keeps its own copy) is pinned and checked by vendored-licenses.ts.
 */
const VENDORED = /(^|\/)third_party\//;
const SKIP = [/^build\//, /^node_modules\//, /^tmp\//, /^\.git\//, VENDORED];

export const name = 'max-file-loc';
export const describe = `every source file is under ${LIMIT} lines`;

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];

  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    if (SKIP.some((re) => re.test(rel))) continue;
    const count = (await Bun.file(`${root}/${rel}`).text()).split('\n').length;
    if (count <= LIMIT) continue;
    findings.push({
      file: rel,
      line: LIMIT,
      message:
        `${count} lines, limit ${LIMIT}. Split by responsibility — one file, one job ` +
        `(docs/standards/code-style.md). Guard: scripts/lint/max-file-loc.ts`,
    });
  }

  return findings;
}

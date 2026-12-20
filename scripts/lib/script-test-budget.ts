/**
 * The per-test CPU budget of the script tests (`bun test scripts/`), as test-budget.ts is the
 * ctest suite's: every gate run pays for every test here, locally and in CI, and the gate shares
 * the machine with builds. A test that built a real precompiled header of <string> took 10 s of
 * CPU, 22-29 s of wall on a loaded box, and timed out the gate at 60 s (scripts/lib/tidy-db.test.ts).
 *
 * Read from the JUnit report the gate's script-tests step writes. A test over the budget in wall
 * time is run again by itself and judged by the CPU it burned, as in test-budget.ts: waiting on a
 * busy machine is not a cost, burning a core is.
 */
import { SCRIPT_TESTS_REPORT } from './gate.ts';

/** CPU seconds one script test may burn, run alone. Most take milliseconds. */
export const SCRIPT_BUDGET_SECONDS = 5;

/**
 * Tests allowed over the budget, by key (`file > describe > test`), each with the reason its
 * cost IS the property under test. Per test, never per file.
 */
export const SCRIPT_EXEMPT: Record<string, string> = {
  'scripts/build-speed.test.ts > a cached clang PCH > does not outlive the build tree it was made in, in another checkout or in the same one':
    'three real CMake configures and builds with clang and ccache: what clang writes into a ' +
    'precompiled header is in no flag to read. ~4.3 s CPU alone, too near the budget to hold ' +
    'under load; one-line header and C++ only already',
};

export class ScriptTestBudgetError extends Error {}

/** One test of the report: its file, the describe blocks around it, its own name. */
export interface ScriptTest {
  file: string;
  path: string[];
  name: string;
}

export const keyOf = (t: ScriptTest) => [t.file, ...t.path, t.name].join(' > ');

const unentity = (text: string) =>
  text
    .replaceAll('&lt;', '<')
    .replaceAll('&gt;', '>')
    .replaceAll('&quot;', '"')
    .replaceAll('&apos;', "'")
    .replaceAll('&amp;', '&');

const attr = (tag: string, name: string) => {
  const value = new RegExp(`\\s${name}="([^"]*)"`).exec(tag)?.[1];
  return value === undefined ? undefined : unentity(value);
};

/**
 * key → the test and its wall seconds, from bun's JUnit report. A file is the outer
 * `<testsuite>`, each describe block a nested one. Throws on a report that holds no test:
 * an empty run proves nothing about the budget.
 */
export function parseJunit(xml: string): Map<string, ScriptTest & { seconds: number }> {
  const tests = new Map<string, ScriptTest & { seconds: number }>();
  const suites: string[] = [];
  for (const [tag] of xml.matchAll(/<\/?testsuite\b[^>]*>|<testcase\b[^>]*>/g)) {
    if (tag.startsWith('</testsuite')) suites.pop();
    else if (tag.startsWith('<testsuite')) {
      if (!tag.endsWith('/>')) suites.push(attr(tag, 'name') ?? '');
    } else {
      const file = attr(tag, 'file');
      const name = attr(tag, 'name');
      const seconds = Number(attr(tag, 'time'));
      if (
        file === undefined ||
        name === undefined ||
        !Number.isFinite(seconds) ||
        suites.length === 0
      )
        throw new ScriptTestBudgetError(`a JUnit testcase without file, name or time: ${tag}`);
      const test = { file, path: suites.slice(1), name, seconds };
      tests.set(keyOf(test), test);
    }
  }
  if (tests.size === 0)
    throw new ScriptTestBudgetError(
      `${SCRIPT_TESTS_REPORT} holds no test: run the gate's script-tests step first (bin/check).`,
    );
  return tests;
}

/**
 * The command that runs `test` alone, from the repo root: its file, filtered to its exact full
 * name (bun joins the describe blocks and the test's own name with spaces). A top-level test
 * named as a describe block and a test inside it joined would run too: its CPU counts against
 * this one, an overcount, never a miss.
 */
export function aloneArgv(test: ScriptTest): string[] {
  const full = [...test.path, test.name].join(' ');
  const exact = `^${full.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}$`;
  return ['bun', 'test', `./${test.file}`, '-t', exact, '--timeout', '60000'];
}

/**
 * Exempt keys whose file the report ran but that it no longer holds: a renamed or deleted
 * test, whose entry would otherwise wait to exempt whatever takes its name. A file the report
 * did not run (a narrowed gate run) proves nothing either way.
 */
export function staleExemptions(
  tests: ReadonlyMap<string, ScriptTest>,
  exempt: Record<string, string> = SCRIPT_EXEMPT,
): string[] {
  const files = new Set([...tests.values()].map((t) => t.file));
  return Object.keys(exempt).filter((key) => {
    const file = key.split(' > ')[0] as string;
    return files.has(file) && !tests.has(key);
  });
}

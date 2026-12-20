/**
 * The per-test CPU budget of the script tests (`bun test scripts/`), as test-budget.ts is the
 * ctest suite's: every gate run pays for every test here, locally and in CI, and the gate shares
 * the machine with builds. A test that built a real precompiled header of <string> took 10 s of
 * CPU, 22-29 s of wall on a loaded box, and timed out the gate at 60 s (scripts/lib/tidy-db.test.ts).
 *
 * Read from the JUnit report the gate's script-tests step writes, and the CPU each test burned
 * in that run (test-cpu.ts): wall time bounds no CPU, as a test may run a build on every core.
 * A test over the budget in CPU there is run again by itself and judged by the CPU it burns
 * alone, as in test-budget.ts.
 */
import { SCRIPT_TESTS_REPORT } from './gate.ts';
import type { CpuRecord } from './test-cpu.ts';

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

/** A test as the report has it: its wall seconds, and whether it was skipped. */
export interface ReportedTest extends ScriptTest {
  seconds: number;
  skipped: boolean;
}

/**
 * key → the test, from bun's JUnit report. A file is the outer `<testsuite>`, each describe
 * block a nested one. Two tests of one key (bun allows the same name twice) are one entry,
 * the slower of the two: re-run alone, the name runs both. Throws on a report that holds no
 * test: an empty run proves nothing about the budget.
 */
export function parseJunit(xml: string): Map<string, ReportedTest> {
  const cases: ReportedTest[] = [];
  const suites: string[] = [];
  for (const [tag] of xml.matchAll(/<\/?testsuite\b[^>]*>|<testcase\b[^>]*>|<skipped\b/g)) {
    if (tag.startsWith('</testsuite')) suites.pop();
    else if (tag.startsWith('<testsuite')) {
      if (!tag.endsWith('/>')) suites.push(attr(tag, 'name') ?? '');
    } else if (tag === '<skipped') {
      const last = cases.at(-1);
      if (last) last.skipped = true;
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
      cases.push({ file, path: suites.slice(1), name, seconds, skipped: false });
    }
  }
  if (cases.length === 0)
    throw new ScriptTestBudgetError(
      `${SCRIPT_TESTS_REPORT} holds no test: run the gate's script-tests step first (bin/check).`,
    );
  const tests = new Map<string, ReportedTest>();
  for (const c of cases) {
    const seen = tests.get(keyOf(c));
    if (!seen) tests.set(keyOf(c), { ...c });
    else {
      seen.seconds = Math.max(seen.seconds, c.seconds);
      seen.skipped &&= c.skipped; // skipped only when no run of the name ran
    }
  }
  return tests;
}

/**
 * When the report's run started, in ms since the epoch: the report is written as the run
 * ends (`modified`), and its root element holds the run's wall seconds. A CPU record from
 * before this is an earlier run's. Bun's per-file timestamps are no bound: they can be
 * later than the file's first test.
 */
export function runStarted(xml: string, modified: number): number {
  const root = /<testsuites\b[^>]*>/.exec(xml)?.[0];
  const seconds = Number(root && attr(root, 'time'));
  if (!Number.isFinite(seconds))
    throw new ScriptTestBudgetError(`${SCRIPT_TESTS_REPORT} has no <testsuites time="…">`);
  return modified - seconds * 1000;
}

/**
 * key → the CPU seconds each test that ran burned in the report's run: the most any record of
 * its file and full name holds (two tests of one name are one key). Pass only that run's
 * records. A test that ran with no record is an error: the run was not the gate's, or the
 * preload did not load.
 */
export function suiteCpu(
  tests: ReadonlyMap<string, ReportedTest>,
  records: readonly CpuRecord[],
): Map<string, number> {
  const recorded = new Map<string, number>();
  for (const r of records) {
    const at = `${r.file}\0${r.name}`;
    recorded.set(at, Math.max(recorded.get(at) ?? 0, r.cpu));
  }
  const cpu = new Map<string, number>();
  for (const [key, t] of tests) {
    if (t.skipped) continue;
    const burned = recorded.get(`${t.file}\0${[...t.path, t.name].join(' ')}`);
    if (burned === undefined)
      throw new ScriptTestBudgetError(
        `no CPU record of '${key}' from the run of ${SCRIPT_TESTS_REPORT}: run the gate's ` +
          `script-tests step (bin/check), which preloads scripts/lib/test-cpu-preload.ts.`,
      );
    cpu.set(key, burned);
  }
  return cpu;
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

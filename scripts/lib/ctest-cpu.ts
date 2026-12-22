/**
 * The CPU each ctest test burned in the gate's own run, for test-budget.ts (issue #393). A
 * test's wall time is no bound on its CPU: one that runs a worker pool on four threads for 3 s
 * burns 12 s. So every suite links tests/support/cpu_record.cpp, which writes, as the test
 * program ends, the CPU it and the children it reaped used (user + system, every thread).
 *
 * The gate's test step (scripts/ctest.ts) starts a run: it empties `<build>/Testing/cpu/`,
 * writes a fresh run id to its `run` file, and hands the id to every test in ULSP_TEST_CPU_RUN.
 * A test writes `<ULSP_TEST_CPU_DIR>/<run>/<record file>`, where ctest sets ULSP_TEST_CPU_DIR to
 * `<build>/Testing/cpu/<suite>` (tests/CMakeLists.txt), and publishes it whole (a temporary
 * file, renamed). ctest run any other way records nothing.
 *
 * The run writes what it ran to files of its own, in `<build>/Testing/cpu/<run>/`, never to the
 * tree's LastTest.log, which any plain `ctest -R` rewrites, before the run's ctest exits or
 * after: `tests.json`, ctest's `--show-only=json-v1` of the run's arguments (each test's
 * command), and `report.xml`, its `--output-junit` report (each test's wall time), kept only
 * when ctest passes. ctest's `--output-log` is no substitute: it is the console's summary,
 * without the commands.
 *
 * A record is matched to its test by what ctest ran: the suite (the command's program) and
 * its `--gtest_filter`, both from `tests.json`. Only the records of the tests the run's report
 * says ran are read (it lists a disabled test too), and only from the run the gate started:
 * another run's, whole or cut short, is never read.
 *
 * A test with no filter is not a gtest (`add_test` by hand): it records nothing, and the
 * budget runs it alone to measure it. A gtest with no record of this run is an error, never
 * a pass: the CPU it burned is unknown.
 *
 * Children are counted with getrusage(RUSAGE_CHILDREN), which Windows lacks: there the
 * recorder writes nothing and the budget refuses to run (test-cpu.ts `assertCpuAccounting`).
 */
import { mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { basename, join } from 'node:path';

import { attr } from './junit.ts';

/** Where the records are, under the build tree. */
export const CTEST_CPU_DIR = 'Testing/cpu';
/** The id of the run the gate started, under the build tree. */
export const CTEST_CPU_RUN_FILE = `${CTEST_CPU_DIR}/run`;
/** The variable that hands the run id to every test (cpu_record.cpp reads it). */
export const CTEST_CPU_RUN_ENV = 'ULSP_TEST_CPU_RUN';
/** What the run ran, ctest's `--show-only=json-v1`, under the build tree. */
const runTests = (run: string) => `${CTEST_CPU_DIR}/${run}/tests.json`;
/** The run's JUnit report, under the build tree: kept by finishRun only when ctest passed. */
const runReport = (run: string) => `${CTEST_CPU_DIR}/${run}/report.xml`;
const pendingReport = (run: string) => `${runReport(run)}.pending`;

export class CtestCpuError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'CtestCpuError';
  }
}

/** What one record holds (cpu_record.cpp writes it). */
export interface CtestCpuRecord {
  filter: string;
  cpu: number;
}

/** The file a test's record is in: the FNV-1a (64-bit) of its filter, as cpu_record.cpp names it. */
export function recordFile(filter: string): string {
  let hash = 14695981039346656037n;
  for (const byte of new TextEncoder().encode(filter))
    hash = ((hash ^ BigInt(byte)) * 1099511628211n) & 0xffffffffffffffffn;
  return `${hash.toString(16).padStart(16, '0')}.json`;
}

/** Empties the records of `build` and stamps a new run: its id, for ULSP_TEST_CPU_RUN. */
export function startRun(build: string): string {
  rmSync(join(build, CTEST_CPU_DIR), { recursive: true, force: true });
  mkdirSync(join(build, CTEST_CPU_DIR), { recursive: true });
  const run = crypto.randomUUID();
  writeFileSync(join(build, CTEST_CPU_RUN_FILE), `${run}\n`);
  return run;
}

/** The id of the run the gate last started in `build`. Throws when none was. */
export function currentRun(build: string): string {
  try {
    return readFileSync(join(build, CTEST_CPU_RUN_FILE), 'utf8').trim();
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ENOENT') throw error;
    throw new CtestCpuError(
      `${build} has no run id (${CTEST_CPU_RUN_FILE}): its tests recorded no CPU. Run them as ` +
        'the gate does: bun run scripts/ctest.ts --preset dev',
    );
  }
}

/** Keeps what `run` is about to run: `listed`, ctest's `--show-only=json-v1` of its arguments. */
export function keepTests(build: string, run: string, listed: string): void {
  parseShowOnlyCommands(listed);
  mkdirSync(join(build, CTEST_CPU_DIR, run), { recursive: true });
  writeFileSync(join(build, runTests(run)), listed);
}

/** The ctest arguments that make `run` write its report to a file of its own. */
export function reportArgs(build: string, run: string): string[] {
  return ['--output-junit', join(build, pendingReport(run))];
}

/** Keeps the report of `run`, just passed: renamed whole, so a run cut short kept none. */
export function finishRun(build: string, run: string): void {
  renameSync(join(build, pendingReport(run)), join(build, runReport(run)));
}

/** The run the gate last started in a build tree: what it ran, and its records. */
export interface RecordedRun {
  /** name → wall seconds, in run order. */
  wall: Map<string, number>;
  commands: Map<string, RanAs>;
  read: RecordReader;
}

/** The run the gate last started in `build`. Throws when it kept no report: it did not pass. */
export function recordedRun(build: string): RecordedRun {
  const run = currentRun(build);
  let report: string;
  try {
    report = readFileSync(join(build, runReport(run)), 'utf8');
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ENOENT') throw error;
    throw new CtestCpuError(
      `run ${run} of ${build} kept no report (${runReport(run)}): it was cut short, or a ` +
        'test failed. Run the tests again as the gate does: bun run scripts/ctest.ts --preset dev',
    );
  }
  return {
    wall: parseCtestJunit(report),
    commands: parseShowOnlyCommands(readFileSync(join(build, runTests(run)), 'utf8')),
    read: readCtestCpu(join(build, CTEST_CPU_DIR), run),
  };
}

/** suite, filter → its record of `run`, read from under `dir`; undefined when it wrote none. */
export type RecordReader = (suite: string, filter: string) => CtestCpuRecord | undefined;

export function readCtestCpu(dir: string, run: string): RecordReader {
  return (suite, filter) => {
    const path = join(dir, suite, run, recordFile(filter));
    let text: string;
    try {
      text = readFileSync(path, 'utf8');
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code === 'ENOENT') return undefined;
      throw error;
    }
    let record: CtestCpuRecord;
    try {
      record = JSON.parse(text) as CtestCpuRecord;
    } catch (error) {
      throw new CtestCpuError(
        `${path} is no CPU record (${(error as Error).message}): cpu_record.cpp publishes ` +
          'one whole, by rename. Run the tests again.',
      );
    }
    if (record.filter !== filter)
      throw new CtestCpuError(
        `${path} names '${record.filter}', not '${filter}': two filters share a record file.`,
      );
    return record;
  };
}

/** What ctest ran for one test: its program's name, and its gtest filter if it has one. */
export interface RanAs {
  suite: string;
  filter: string | undefined;
}

/** Why ctest skipped a test whose program ran: its exit code, or a line it printed. */
const SKIPPED_AFTER_RUNNING = /^(SKIP_RETURN_CODE=\d+|SKIP_REGULAR_EXPRESSION_MATCHED)$/;

/**
 * Whether ctest ran the program of a test, by its testcase's `status` and its first child
 * (`skipped`, start tag) in the report. `run`: it ran. `disabled` (the DISABLED property;
 * gtest_discover_tests sets it on a DISABLED_ gtest): nothing ran. `notrun` with a skip
 * message: it ran and was skipped (GTEST_SKIP matches the SKIP_REGULAR_EXPRESSION that
 * gtest_discover_tests sets), so a gtest left a record as it ended. Anything else, a failure
 * or a test ctest did not start for another reason, is no outcome of a run that passed: thrown.
 */
function ranProgram(name: string, status: string | undefined, skipped: string | undefined) {
  if (status === 'run') return true;
  if (status === 'disabled') return false;
  const why = skipped === undefined ? undefined : attr(skipped, 'message');
  if (status === 'notrun' && why !== undefined && SKIPPED_AFTER_RUNNING.test(why)) return true;
  throw new CtestCpuError(
    `the run's JUnit report says '${name}' ${status === undefined ? 'has no status' : `has status '${status}'`}` +
      `${why === undefined ? '' : ` (${why})`}: no outcome of a run that passed. If a newer ctest ` +
      'writes it for a test that passed or was skipped, teach ranProgram (scripts/lib/ctest-cpu.ts).',
  );
}

/**
 * name → seconds, in run order, of the tests whose program ran, from ctest's `--output-junit`
 * report; a disabled test, listed though nothing ran, is left out. A test's output is escaped
 * inside it, so a tag it prints is never read as one. Throws on a report that holds no test
 * that ran: an empty run proves nothing about the budget.
 */
export function parseCtestJunit(xml: string): Map<string, number> {
  const times = new Map<string, number>();
  for (const [, tag = '', skipped] of xml.matchAll(/(<testcase\b[^>]*>)\s*(<skipped\b[^>]*>)?/g)) {
    const name = attr(tag, 'name');
    const seconds = Number(attr(tag, 'time'));
    if (name === undefined || !Number.isFinite(seconds))
      throw new CtestCpuError(`a ctest JUnit testcase without name or time: ${tag}`);
    if (ranProgram(name, attr(tag, 'status'), skipped)) times.set(name, seconds);
  }
  if (times.size === 0)
    throw new CtestCpuError(
      "the run's JUnit report holds no test that ran: run them as the gate does: " +
        'bun run scripts/ctest.ts --preset dev. An empty run proves nothing about the budget.',
    );
  return times;
}

/** name → what ctest runs for it, from its `--show-only=json-v1` output. */
export function parseShowOnlyCommands(json: string): Map<string, RanAs> {
  let parsed: unknown;
  try {
    parsed = JSON.parse(json);
  } catch (error) {
    throw new CtestCpuError(
      `ctest --show-only=json-v1 printed what is no JSON (${(error as Error).message}): ` +
        json.slice(0, 200),
    );
  }
  const tests = (parsed as { tests?: unknown })?.tests;
  if (!Array.isArray(tests))
    throw new CtestCpuError(
      'ctest --show-only=json-v1 printed no `tests` array: is this a configured build?',
    );
  const commands = new Map<string, RanAs>();
  for (const test of tests as Array<{ name?: unknown; command?: unknown }>) {
    const argv = test.command;
    if (typeof test.name !== 'string' || !Array.isArray(argv) || typeof argv[0] !== 'string')
      throw new CtestCpuError(
        `ctest lists a test with no name or command: ${JSON.stringify(test)}`,
      );
    const filter = (argv as string[]).find((a) => a.startsWith('--gtest_filter='));
    commands.set(test.name, {
      suite: basename(argv[0]).replace(/\.exe$/, ''),
      filter: filter?.slice('--gtest_filter='.length),
    });
  }
  return commands;
}

/** The CPU of the tests that recorded theirs, and the names of those that cannot. */
export interface SuiteCpu {
  cpu: Map<string, number>;
  /** Not gtests: nothing records their CPU, so the budget measures them alone. */
  unrecorded: string[];
}

/**
 * Each test of the run (`times`, from its report) → the CPU it burned in it. Throws for a
 * gtest with no record of this run: never judged by its wall time, which bounds no CPU.
 */
export function suiteCpu(
  times: Map<string, number>,
  commands: Map<string, RanAs>,
  read: RecordReader,
): SuiteCpu {
  const cpu = new Map<string, number>();
  const unrecorded: string[] = [];
  const missing: string[] = [];
  for (const name of times.keys()) {
    const ran = commands.get(name);
    if (ran === undefined)
      throw new CtestCpuError(`the run's tests.json lists no command for '${name}'`);
    if (ran.filter === undefined) {
      unrecorded.push(name);
      continue;
    }
    const record = read(ran.suite, ran.filter);
    if (record === undefined) missing.push(name);
    else cpu.set(name, record.cpu);
  }
  if (missing.length > 0)
    throw new CtestCpuError(
      `${missing.length} test(s) left no CPU record of this run under ${CTEST_CPU_DIR}/, e.g. ` +
        `'${missing[0]}'. A tree configured before the recorder existed: reconfigure ` +
        '(cmake --preset dev) and run the tests again (bun run scripts/ctest.ts --preset dev). ' +
        'Otherwise the test ended without returning from main (an _exit, a crash): it must end ' +
        'as a gtest does.',
    );
  return { cpu, unrecorded };
}

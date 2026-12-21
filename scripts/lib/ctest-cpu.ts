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
 * When ctest passes, scripts/ctest.ts keeps its LastTest.log beside the run's records, in
 * `<build>/Testing/cpu/<run>/`: a later plain `ctest` rewrites the tree's LastTest.log and
 * leaves the run id and records as they were, so the budget reads the log the run kept.
 *
 * A record is matched to its test by what ctest ran: the suite (the command's program) and
 * its `--gtest_filter`, both from the run's log. Only the records of the tests in that log are
 * read, and only from the run the gate started: another run's, whole or cut short, is never
 * read.
 *
 * A test with no filter is not a gtest (`add_test` by hand): it records nothing, and the
 * budget runs it alone to measure it. A gtest with no record of this run is an error, never
 * a pass: the CPU it burned is unknown.
 *
 * Children are counted with getrusage(RUSAGE_CHILDREN), which Windows lacks: there the
 * recorder writes nothing and the budget refuses to run (test-cpu.ts `assertCpuAccounting`).
 */
import { copyFileSync, mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { basename, join } from 'node:path';

/** Where the records are, under the build tree. */
export const CTEST_CPU_DIR = 'Testing/cpu';
/** The id of the run the gate started, under the build tree. */
export const CTEST_CPU_RUN_FILE = `${CTEST_CPU_DIR}/run`;
/** The variable that hands the run id to every test (cpu_record.cpp reads it). */
export const CTEST_CPU_RUN_ENV = 'ULSP_TEST_CPU_RUN';
/** Where ctest writes the log of its last run, under the build tree. */
export const CTEST_LAST_LOG = 'Testing/Temporary/LastTest.log';
/** Where scripts/ctest.ts keeps the log of `run`, under the build tree. */
const runLog = (run: string) => `${CTEST_CPU_DIR}/${run}/LastTest.log`;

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

/**
 * Keeps the LastTest.log of `run`, just finished, beside its records: published whole (a
 * temporary file, renamed), so a run cut short while keeping it kept none.
 */
export function finishRun(build: string, run: string): void {
  const kept = join(build, runLog(run));
  mkdirSync(join(build, CTEST_CPU_DIR, run), { recursive: true });
  copyFileSync(join(build, CTEST_LAST_LOG), `${kept}.tmp`);
  renameSync(`${kept}.tmp`, kept);
}

/** The run the gate last started in a build tree: the log it kept, and its records. */
export interface RecordedRun {
  log: string;
  read: RecordReader;
}

/** The run the gate last started in `build`. Throws when it kept no log: it did not pass. */
export function recordedRun(build: string): RecordedRun {
  const run = currentRun(build);
  let log: string;
  try {
    log = readFileSync(join(build, runLog(run)), 'utf8');
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ENOENT') throw error;
    throw new CtestCpuError(
      `run ${run} of ${build} kept no log (${runLog(run)}): it was cut short, or a test ` +
        'failed. Run the tests again as the gate does: bun run scripts/ctest.ts --preset dev',
    );
  }
  return { log, read: readCtestCpu(join(build, CTEST_CPU_DIR), run) };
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

/**
 * name → what ctest ran, from LastTest.log: the first `Command:` line of each test's block,
 * which ctest writes before the test's output (a look-alike line the test prints comes after).
 */
export function parseLastTestCommands(text: string): Map<string, RanAs> {
  const commands = new Map<string, RanAs>();
  let current: string | undefined;
  for (const line of text.split('\n')) {
    const test = /^\d+\/\d+ Test: (.+)$/.exec(line);
    if (test) {
      current = test[1];
      continue;
    }
    if (current === undefined || !line.startsWith('Command: ')) continue;
    const argv = [...line.slice('Command: '.length).matchAll(/"([^"]*)"/g)].map((m) => m[1] ?? '');
    const program = argv[0];
    if (program === undefined)
      throw new CtestCpuError(`LastTest.log names no program for '${current}': ${line}`);
    const filter = argv.find((a) => a.startsWith('--gtest_filter='));
    commands.set(current, {
      suite: basename(program).replace(/\.exe$/, ''),
      filter: filter?.slice('--gtest_filter='.length),
    });
    current = undefined;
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
 * Each test of the run (`times`, from LastTest.log) → the CPU it burned in it. Throws for a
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
      throw new CtestCpuError(`LastTest.log has no Command line for '${name}'`);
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

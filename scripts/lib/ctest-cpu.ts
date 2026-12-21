/**
 * The CPU each ctest test burned in the gate's own run, for test-budget.ts (issue #393). A
 * test's wall time is no bound on its CPU: one that runs a worker pool on four threads for 3 s
 * burns 12 s. So every suite links tests/support/cpu_record.cpp, which writes, as the test
 * program ends, the CPU it and the children it reaped used (user + system, every thread) to
 * `<build>/Testing/cpu/<suite>/`, the directory ctest hands each test in ULSP_TEST_CPU_DIR
 * (tests/CMakeLists.txt).
 *
 * A record is matched to its test by what ctest ran: the suite (the command's program) and
 * its `--gtest_filter`, both from LastTest.log. It is overwritten by the next run of the same
 * test, and must be no older than the run the log describes.
 *
 * A test with no filter is not a gtest (`add_test` by hand): it records nothing, and the
 * budget runs it alone to measure it. A gtest with no record of this run is an error, never
 * a pass: the CPU it burned is unknown.
 *
 * Children are counted with getrusage(RUSAGE_CHILDREN), which Windows lacks: there the
 * recorder writes nothing and the budget refuses to run (test-cpu.ts `assertCpuAccounting`).
 */
import { readdirSync, readFileSync } from 'node:fs';
import { basename, join } from 'node:path';

/** Where the records are, under the build tree. */
export const CTEST_CPU_DIR = 'Testing/cpu';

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
  /** Milliseconds since the epoch, as the test program ended. */
  at: number;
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

const MONTHS = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];

/**
 * When the run began, from LastTest.log's `Start testing: Dec 21 12:57 CET`: local time, to the
 * minute, with no year (the latest one that is not in the future). Throws on a log without it.
 */
export function runStart(text: string, now: Date = new Date()): number {
  const found = /^Start testing: (\w{3}) (\d{1,2}) (\d{2}):(\d{2})/m.exec(text);
  const month = MONTHS.indexOf(found?.[1] ?? '');
  if (found === null || month < 0)
    throw new CtestCpuError(
      'LastTest.log has no `Start testing:` line: cannot tell this run’s CPU records from an ' +
        'older one’s. Run `ctest --preset dev` again.',
    );
  const at = (year: number) =>
    new Date(year, month, Number(found[2]), Number(found[3]), Number(found[4])).getTime();
  const thisYear = at(now.getFullYear());
  return thisYear <= now.getTime() + 24 * 3600 * 1000 ? thisYear : at(now.getFullYear() - 1);
}

/** `suite` + `filter` → its record, from every suite directory under `dir`. */
export function readCtestCpu(dir: string): Map<string, CtestCpuRecord> {
  const records = new Map<string, CtestCpuRecord>();
  let suites: string[];
  try {
    suites = readdirSync(dir);
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ENOENT') return records;
    throw error;
  }
  for (const suite of suites) {
    for (const file of readdirSync(join(dir, suite)).filter((f) => f.endsWith('.json'))) {
      const record = JSON.parse(readFileSync(join(dir, suite, file), 'utf8')) as CtestCpuRecord;
      records.set(recordKey(suite, record.filter), record);
    }
  }
  return records;
}

const recordKey = (suite: string, filter: string) => `${suite}\n${filter}`;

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
  records: Map<string, CtestCpuRecord>,
  start: number,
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
    const record = records.get(recordKey(ran.suite, ran.filter));
    if (record === undefined || record.at < start) missing.push(name);
    else cpu.set(name, record.cpu);
  }
  if (missing.length > 0)
    throw new CtestCpuError(
      `${missing.length} test(s) left no CPU record of this run under ${CTEST_CPU_DIR}/, e.g. ` +
        `'${missing[0]}'. A tree configured before the recorder existed: reconfigure ` +
        '(cmake --preset dev) and run ctest again. Otherwise the test ended without returning ' +
        'from main (an _exit, a crash): it must end as a gtest does.',
    );
  return { cpu, unrecorded };
}

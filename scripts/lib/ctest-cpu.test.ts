import { describe, expect, it } from 'bun:test';
import { existsSync, mkdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import {
  CTEST_CPU_DIR,
  CTEST_CPU_RUN_FILE,
  CtestCpuError,
  type CtestCpuRecord,
  currentRun,
  finishRun,
  keepTests,
  parseCtestJunit,
  parseShowOnlyCommands,
  readCtestCpu,
  recordedRun,
  recordFile,
  reportArgs,
  startRun,
  suiteCpu,
} from './ctest-cpu.ts';
import { scratchDir } from './scratch.ts';
import { BUDGET_SECONDS, overBudgetAlone } from './test-budget.ts';

type Entry = [name: string, argv: string[], wall: number];

/** ctest's `--output-junit` report, trimmed: each test's output escaped, a look-alike included. */
const junit = (entries: Entry[]) =>
  `<?xml version="1.0" encoding="UTF-8"?>\n<testsuite name="(empty)" tests="${entries.length}">\n` +
  entries
    .map(
      ([name, , secs]) =>
        `\t<testcase name="${name}" classname="${name}" time="${secs}" status="run">\n` +
        '\t\t<properties/>\n' +
        '\t\t<system-out>&lt;testcase name="Lie.Lie" time="99"&gt;\n</system-out>\n' +
        '\t</testcase>\n',
    )
    .join('') +
  '</testsuite>\n';

/** ctest's `--show-only=json-v1`, trimmed to what is read. */
const listed = (entries: Entry[]) =>
  JSON.stringify({
    kind: 'ctestInfo',
    tests: entries.map(([name, command]) => ({ name, command })),
  });

/** The wall times and commands of a run of `entries`, as recordedRun reads them. */
const ran = (entries: Entry[]) =>
  [parseCtestJunit(junit(entries)), parseShowOnlyCommands(listed(entries))] as const;

const gtest = (suite: string, filter: string) => [
  `/build/tests/engine/${suite}`,
  `--gtest_filter=${filter}`,
  '--gtest_also_run_disabled_tests',
];

const record = (filter: string, cpu: number): CtestCpuRecord => ({ filter, cpu });
/** Records by `<suite>\n<filter>`, as readCtestCpu hands them out. */
const reader = (records: Map<string, CtestCpuRecord>) => (suite: string, filter: string) =>
  records.get(`${suite}\n${filter}`);

describe('ctest CPU', () => {
  it('reads what ctest ran for each test, and its time, never a line the test printed', () => {
    const [wall, commands] = ran([
      ['engine_pool_test.Pool.Spins', gtest('engine_pool_test', 'Pool.Spins'), 3],
      ['engine_cli_smoke.version', ['/build/ulsp', '--version'], 0.1],
    ]);
    expect([...commands]).toEqual([
      ['engine_pool_test.Pool.Spins', { suite: 'engine_pool_test', filter: 'Pool.Spins' }],
      ['engine_cli_smoke.version', { suite: 'ulsp', filter: undefined }],
    ]);
    expect([...wall]).toEqual([
      ['engine_pool_test.Pool.Spins', 3],
      ['engine_cli_smoke.version', 0.1],
    ]);
  });

  it('decodes a name the report escapes', () => {
    const xml =
      '<testsuite><testcase name="a&amp;&lt;b&gt;&quot;c" time="1"></testcase></testsuite>';
    expect([...parseCtestJunit(xml)]).toEqual([['a&<b>"c', 1]]);
  });

  it('refuses a report with no test, and a test with no command', () => {
    expect(() => parseCtestJunit('<testsuite tests="0">\n</testsuite>\n')).toThrow(
      /holds no test.*empty run proves nothing/,
    );
    expect(() => parseShowOnlyCommands('{"tests":[{"name":"a.A.b"}]}')).toThrow(CtestCpuError);
    expect(() => parseShowOnlyCommands('{}')).toThrow(/no `tests` array/);
  });

  // The reproducer of issue #393: N threads spinning for B/N + 1 s each passed a wall screen.
  it('screens a multithreaded test by the CPU it burned, not its wall time', async () => {
    const threads = 4;
    const wall = BUDGET_SECONDS / threads + 1;
    const [times, commands] = ran([
      ['engine_pool_test.Pool.Spins', gtest('engine_pool_test', 'Pool.Spins'), wall],
      ['engine_pool_test.Pool.Idles', gtest('engine_pool_test', 'Pool.Idles'), 0.2],
    ]);
    const records = new Map([
      ['engine_pool_test\nPool.Spins', record('Pool.Spins', threads * wall)],
      ['engine_pool_test\nPool.Idles', record('Pool.Idles', 0.1)],
    ]);
    const { cpu, unrecorded } = suiteCpu(times, commands, reader(records));
    expect(unrecorded).toEqual([]);
    const measured: string[] = [];
    const over = await overBudgetAlone(cpu, async (name) => {
      measured.push(name);
      return { wall, cpu: threads * wall };
    });
    expect(measured).toEqual(['engine_pool_test.Pool.Spins']);
    expect(over.map((o) => o.name)).toEqual(['engine_pool_test.Pool.Spins']);
  });

  it('measures alone every test that is not a gtest, whatever its wall time', async () => {
    const [times, commands] = ran([
      ['engine_cli_smoke.version', ['/build/ulsp', '--version'], 0.1],
    ]);
    const { cpu, unrecorded } = suiteCpu(times, commands, reader(new Map()));
    expect(cpu.size).toBe(0);
    expect(unrecorded).toEqual(['engine_cli_smoke.version']);
    const measured: string[] = [];
    const over = await overBudgetAlone(
      cpu,
      async (name) => {
        measured.push(name);
        return { wall: 0.1, cpu: 0.05 };
      },
      {},
      BUDGET_SECONDS,
      new Map([['engine_cli_smoke.version', 0.1]]),
    );
    expect(measured).toEqual(['engine_cli_smoke.version']);
    expect(over).toEqual([]);
  });

  it('refuses a gtest with no record of this run: its CPU is unknown', () => {
    const [times, commands] = ran([
      ['engine_pool_test.Pool.Spins', gtest('engine_pool_test', 'Pool.Spins'), 3],
    ]);
    const judge = (records: Map<string, CtestCpuRecord>) => () =>
      suiteCpu(times, commands, reader(records));
    expect(judge(new Map())).toThrow(/left no CPU record of this run.*Pool\.Spins/);
    // Another suite's test of the same name is not this one's.
    const other = new Map([['engine_other_test\nPool.Spins', record('Pool.Spins', 1)]]);
    expect(judge(other)).toThrow(CtestCpuError);
  });

  // cpu_record.cpp names a record by the FNV-1a (64-bit) of its filter: the published vectors.
  it('names a record file as cpu_record.cpp does', () => {
    expect(recordFile('')).toBe('cbf29ce484222325.json');
    expect(recordFile('a')).toBe('af63dc4c8601ec8c.json');
    expect(recordFile('foobar')).toBe('85944171f73967e8.json');
  });

  /** Writes `<dir>/<suite>/<run>/<record file of filter>` holding `text`. */
  const put = async (dir: string, suite: string, run: string, filter: string, text: string) => {
    mkdirSync(join(dir, suite, run), { recursive: true });
    await Bun.write(join(dir, suite, run, recordFile(filter)), text);
  };

  it("reads a test's record of this run only, never another run's", async () => {
    using scratch = scratchDir('ulsp-ctest-cpu-');
    await put(scratch.dir, 'engine_pool_test', 'now', 'Pool.Spins', '{"filter":"Pool.Spins",');
    await put(
      scratch.dir,
      'engine_pool_test',
      'old',
      'Pool.Idles',
      '{"filter":"Pool.Idles","cpu":',
    );
    await put(
      scratch.dir,
      'engine_pool_test',
      'old',
      'Pool.Spins',
      `${JSON.stringify(record('Pool.Spins', 3))}\n`,
    );
    await put(
      scratch.dir,
      'engine_pool_test',
      'new',
      'Pool.Spins',
      `${JSON.stringify(record('Pool.Spins', 12.5))}\n`,
    );
    const read = readCtestCpu(scratch.dir, 'new');
    expect(read('engine_pool_test', 'Pool.Spins')).toEqual(record('Pool.Spins', 12.5));
    // A test of another run, its record cut short, is neither read nor judged.
    expect(read('engine_pool_test', 'Pool.Idles')).toBeUndefined();
    expect(read('engine_other_test', 'Pool.Spins')).toBeUndefined();
    // A record of this run that does not parse, or names another filter, is an error.
    expect(() => readCtestCpu(scratch.dir, 'now')('engine_pool_test', 'Pool.Spins')).toThrow(
      CtestCpuError,
    );
    await put(scratch.dir, 'engine_pool_test', 'new', 'X.Y', JSON.stringify(record('Z.W', 1)));
    expect(() => read('engine_pool_test', 'X.Y')).toThrow(/names 'Z\.W', not 'X\.Y'/);
  });

  it("starts a run: its own id, no earlier run's records", async () => {
    using scratch = scratchDir('ulsp-ctest-cpu-');
    await put(join(scratch.dir, CTEST_CPU_DIR), 'engine_pool_test', 'old', 'A.B', '{');
    expect(() => currentRun(scratch.dir)).toThrow(/no run id.*scripts\/ctest\.ts/);
    const run = startRun(scratch.dir);
    expect(run).toMatch(/^[0-9a-f-]{36}$/);
    expect(startRun(scratch.dir)).not.toBe(run);
    expect(existsSync(join(scratch.dir, CTEST_CPU_DIR, 'engine_pool_test'))).toBe(false);
    expect(currentRun(scratch.dir)).toBe(
      readFileSync(join(scratch.dir, CTEST_CPU_RUN_FILE), 'utf8').trim(),
    );
  });

  it('reads the report a run kept, and refuses a run that kept none', async () => {
    using scratch = scratchDir('ulsp-ctest-cpu-');
    const entries: Entry[] = [
      ['engine_pool_test.Pool.Spins', gtest('engine_pool_test', 'Pool.Spins'), 3],
    ];
    const run = startRun(scratch.dir);
    keepTests(scratch.dir, run, listed(entries));
    const [flag, pending] = reportArgs(scratch.dir, run);
    expect(flag).toBe('--output-junit');
    await Bun.write(pending ?? '', junit(entries));
    // Cut short, or its tests failed: scripts/ctest.ts kept no report of it.
    expect(() => recordedRun(scratch.dir)).toThrow(/kept no report.*scripts\/ctest\.ts/);
    finishRun(scratch.dir, run);
    const kept = recordedRun(scratch.dir);
    expect([...kept.wall]).toEqual([['engine_pool_test.Pool.Spins', 3]]);
    expect(kept.commands.get('engine_pool_test.Pool.Spins')?.filter).toBe('Pool.Spins');
    // The next run starts with no report of its own.
    startRun(scratch.dir);
    expect(() => recordedRun(scratch.dir)).toThrow(CtestCpuError);
  });

  it('keeps no listing that is not one', () => {
    using scratch = scratchDir('ulsp-ctest-cpu-');
    const run = startRun(scratch.dir);
    expect(() => keepTests(scratch.dir, run, 'ctest: no such preset')).toThrow(
      /is no JSON.*ctest: no such preset/,
    );
  });
});

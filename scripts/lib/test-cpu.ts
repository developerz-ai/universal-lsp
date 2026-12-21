/**
 * The CPU each script test burns in the gate's own run, for script-test-budget.ts. A test's
 * wall time is no bound on its CPU: one that runs ninja on four cores for 2 s burns 8 s. So
 * the gate's script-tests step (scripts/script-tests.ts) preloads test-cpu-preload.ts, which
 * records, around every test, the CPU its process and the children it reaped used: user +
 * system, every thread.
 *
 * One file of records per test process (`bun test --parallel` runs several), each record
 * stamped with the run id script-tests.ts hands every process and writes beside the report:
 * the budget reads the records of the report's own run, and no other.
 *
 * Children are counted with getrusage(RUSAGE_CHILDREN), which Linux and macOS have and
 * Windows does not: there the step refuses to run (`assertCpuAccounting`), never judges a
 * test by a part of its CPU.
 */
import { dlopen, ptr } from 'bun:ffi';
import { appendFileSync, mkdirSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import { SCRIPT_TESTS_DIR } from './gate.ts';

/** Where the preload writes, from the repo root. */
export const SCRIPT_TESTS_CPU_DIR = `${SCRIPT_TESTS_DIR}/cpu`;
/** The run id script-tests.ts writes, from the repo root. */
export const SCRIPT_TESTS_RUN = `${SCRIPT_TESTS_DIR}/run`;
/** The variable that hands the run id to every test process. */
export const RUN_ENV = 'ULSP_SCRIPT_TESTS_RUN';

export class TestCpuError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'TestCpuError';
  }
}

/** One test's run: its file (repo-relative), its full name (describe blocks and name, spaced). */
export interface CpuRecord {
  file: string;
  name: string;
  cpu: number;
  run: string;
}

/** Throws where a child's CPU cannot be counted. */
export function assertCpuAccounting(platform: NodeJS.Platform = process.platform): void {
  if (platform !== 'linux' && platform !== 'darwin')
    throw new TestCpuError(
      `per-test CPU needs getrusage(RUSAGE_CHILDREN), which ${platform} lacks: run the gate's ` +
        'script-tests step on Linux or macOS (on Windows, in WSL). `bun test scripts/` runs ' +
        'the tests anywhere, without judging their CPU.',
    );
}

const RUSAGE_CHILDREN = -1;

function getrusage() {
  assertCpuAccounting();
  const fn = { args: ['i32', 'ptr'], returns: 'i32' } as const;
  const lib = process.platform === 'darwin' ? 'libSystem.B.dylib' : 'libc.so.6';
  return dlopen(lib, { getrusage: fn }).symbols.getrusage;
}
let loaded: ReturnType<typeof getrusage> | undefined;

/**
 * CPU seconds of the children this process has reaped, and theirs: getrusage(RUSAGE_CHILDREN).
 * `struct rusage` opens with ru_utime and ru_stime, two `struct timeval`s of 16 bytes each on
 * 64-bit Linux and macOS; tv_usec is below 10^6, so its low 32 bits are all of it.
 */
function childrenSeconds(): number {
  loaded ??= getrusage();
  const usage = new Int32Array(64); // 256 bytes: more than any struct rusage
  if (loaded(RUSAGE_CHILDREN, ptr(usage)) !== 0)
    throw new TestCpuError('getrusage(RUSAGE_CHILDREN) failed: cannot judge a test by its CPU');
  const seconds = (at: number) => Number(new BigInt64Array(usage.buffer, at, 1)[0]);
  const micros = (at: number) => usage[at / 4 + 2] as number;
  return seconds(0) + micros(0) / 1e6 + seconds(16) + micros(16) / 1e6;
}

/** CPU seconds this process (every thread) and its reaped children have used so far. */
export function cpuSeconds(): number {
  const own = process.cpuUsage();
  return (own.user + own.system) / 1e6 + childrenSeconds();
}

/** Append one record to this process's file under `dir`. */
export function writeRecord(dir: string, record: CpuRecord): void {
  mkdirSync(dir, { recursive: true });
  appendFileSync(join(dir, `${process.pid}.jsonl`), `${JSON.stringify(record)}\n`);
}

/** Every record under `dir` of the run `run`. */
export function readRecords(dir: string, run: string): CpuRecord[] {
  let files: string[];
  try {
    files = readdirSync(dir).filter((f) => f.endsWith('.jsonl'));
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ENOENT') return [];
    throw error;
  }
  return files.flatMap((f) =>
    readFileSync(join(dir, f), 'utf8')
      .split('\n')
      .filter(Boolean)
      .map((line) => JSON.parse(line) as CpuRecord)
      .filter((r) => r.run === run),
  );
}

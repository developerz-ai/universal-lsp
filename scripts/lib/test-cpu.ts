/**
 * The CPU each script test burns in the gate's own run, for script-test-budget.ts. A test's
 * wall time is no bound on its CPU: one that runs ninja on four cores for 2 s burns 8 s. So
 * the gate's script-tests step preloads test-cpu-preload.ts, which records, around every
 * test, the CPU this process and the children it reaped used: user + system, every thread.
 *
 * One file of records per test process (`bun test --parallel` runs several), each record a
 * JSON line stamped with when its test started, so a record from an earlier run is told
 * apart from this one's by when the JUnit report says its run began.
 */
import { dlopen, ptr } from 'bun:ffi';
import { appendFileSync, mkdirSync, readdirSync, readFileSync, rmSync } from 'node:fs';
import { join } from 'node:path';

/** Where the preload writes, from the repo root. */
export const SCRIPT_TESTS_CPU_DIR = 'build/script-tests-cpu';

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
  /** When the test started, in ms since the epoch. */
  at: number;
}

const RUSAGE_CHILDREN = -1;

function getrusage() {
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

/**
 * Every record under `dir` from `since` (ms since the epoch) on. A file that holds only
 * older records is an earlier run's, and is deleted.
 */
export function readRecords(dir: string, since: number): CpuRecord[] {
  let files: string[];
  try {
    files = readdirSync(dir).filter((f) => f.endsWith('.jsonl'));
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ENOENT') return [];
    throw error;
  }
  const records: CpuRecord[] = [];
  for (const f of files) {
    const path = join(dir, f);
    const all = readFileSync(path, 'utf8')
      .split('\n')
      .filter(Boolean)
      .map((line) => JSON.parse(line) as CpuRecord);
    const fresh = all.filter((r) => r.at >= since);
    if (fresh.length === 0) rmSync(path, { force: true });
    records.push(...fresh);
  }
  return records;
}

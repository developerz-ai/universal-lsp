/**
 * What scripts/ctest.ts leaves in a build tree, under `Testing/`: `run.json`, the run just
 * passed (scripts/test-budget.ts judges it); `failed.json`, the names of the tests that failed in
 * the last run that ended, for `--rerun-failed`; and `times.json`, the seconds each test took when
 * it last ran, by which the next run cuts its batches (test-batches.ts).
 */
import { mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import type { Test } from './ctest-list.ts';
import type { Verdict } from './test-runner.ts';

const RUN = 'Testing/run.json';
const FAILED = 'Testing/failed.json';
const TIMES = 'Testing/times.json';
/** CTest's own list, by number: a plain `ctest --rerun-failed` runs these, or all without it. */
const CTEST_FAILED = 'Testing/Temporary/LastTestsFailed.log';

export class TestRunError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'TestRunError';
  }
}

/** A test of a run that passed, and what it cost there. */
export interface Ran {
  test: Test;
  wall: number;
  /** Undefined on Windows, which cannot tell. */
  cpu?: number;
}

function read(path: string): unknown {
  try {
    return JSON.parse(readFileSync(path, 'utf8'));
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ENOENT') return undefined;
    throw new TestRunError(`${path}: ${(error as Error).message}. Fix: delete it, run the tests`);
  }
}

/** Whole or not at all: a run cut short leaves the file it found. */
function write(path: string, value: unknown): void {
  writeFileSync(`${path}.new`, JSON.stringify(value));
  renameSync(`${path}.new`, path);
}

/** A run begins: the one before it, ours or a plain ctest's, is no longer the last. */
export function startRun(build: string): void {
  mkdirSync(join(build, 'Testing'), { recursive: true });
  for (const path of [RUN, CTEST_FAILED]) rmSync(join(build, path), { force: true });
}

export function finishRun(build: string, verdicts: readonly Verdict[]): void {
  const times = Object.fromEntries(testTimes(build));
  for (const { test, wall } of verdicts) times[test.name] = Number(wall.toFixed(3));
  write(join(build, TIMES), times);
  const failed = verdicts.filter(({ outcome }) => outcome === 'failed');
  write(
    join(build, FAILED),
    failed.map(({ test }) => test.name),
  );
  if (failed.length > 0) return;
  const ran: Ran[] = verdicts.map(({ test, wall, cpu }) => ({
    test,
    wall,
    ...(cpu === undefined ? {} : { cpu }),
  }));
  write(join(build, RUN), ran);
}

/** The run last started in `build`. Throws when it did not pass, or none was. */
export function lastRun(build: string): Ran[] {
  const ran = read(join(build, RUN)) as Ran[] | undefined;
  if (ran === undefined)
    throw new TestRunError(
      `${build} has no ${RUN}: its last run was cut short, or a test failed. Run the tests as ` +
        'the gate does: bun run scripts/ctest.ts --preset dev',
    );
  return ran;
}

/** The names of the tests that failed in the last run of `build` that ended. */
export function lastFailed(build: string): string[] {
  const failed = read(join(build, FAILED)) as string[] | undefined;
  if (failed === undefined)
    throw new TestRunError(`${build} has no ${FAILED}: no run of its tests has ended yet`);
  return failed;
}

/**
 * Of `tests`, those that failed in the last run; of a suite that was not built then, all. Throws
 * for one that is gone: green over the others would read as if it had been fixed.
 */
export function failedOf(build: string, tests: readonly Test[]): Test[] {
  const unbuilt = ({ suite }: Test) => `${suite}_NOT_BUILT`;
  const failed = new Set(lastFailed(build));
  const again = tests.filter((test) => failed.has(test.name) || failed.has(unbuilt(test)));
  const listed = new Set(again.flatMap((test) => [test.name, unbuilt(test)]));
  const gone = [...failed].filter((name) => !listed.has(name));
  if (gone.length > 0)
    throw new TestRunError(
      `ctest no longer lists ${gone.length} of the ${failed.size} tests that failed:\n` +
        `   ${gone.join('\n   ')}\nRenamed or removed? Select what to run instead with -R <regex>.`,
    );
  return again;
}

/** Test name → the seconds it last took in `build`. */
export const testTimes = (build: string): Map<string, number> =>
  new Map(Object.entries((read(join(build, TIMES)) ?? {}) as Record<string, number>));

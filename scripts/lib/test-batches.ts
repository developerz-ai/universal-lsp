/**
 * Which tests share a process (scripts/ctest.ts). A suite starts by loading: the resolver's
 * compiles the queries of the languages a test names, half a second for a test of 40 ms. In one
 * process it does so once. So the tests of a binary run in batches of neighbours, big enough that
 * the start does not count and small enough that the last one does not leave the others waiting.
 *
 * Neighbours, in the binary's own order: they share a language, or what their suite sets up.
 */
import type { Test } from './ctest-list.ts';

export interface Batch {
  /** One, or gtests of one binary with the same environment. */
  tests: Test[];
  /** Seconds it is expected to take: what orders the run, never what it is judged by. */
  seconds: number;
  slots: number;
}

/** Test name → seconds it took, where it is known. */
export type Times = ReadonlyMap<string, number>;

/** A test nothing is known of. */
const UNKNOWN_SECONDS = 0.2;

/** Seconds of work a batch aims at. */
export const BATCH_SECONDS = 5;

const shares = (test: Test) =>
  test.filter !== undefined && !test.isolated
    ? JSON.stringify([
        test.argv.filter((word) => !word.startsWith('--gtest_filter=')),
        test.cwd,
        test.env,
        test.slots,
      ])
    : undefined;

/** What `test` belongs to in its binary: `Case` of `Case.Name`, `Every/Case` of `Every/Case.Name/3`. */
const caseOf = ({ filter = '' }: Test) => filter.slice(0, filter.indexOf('.'));

/** Neighbours cut into batches of about `aim` seconds, between two gtest suites when one is near. */
function cut(tests: readonly Test[], seconds: (test: Test) => number, aim: number): Test[][] {
  /**
   * What is left of the work, shared out evenly: no batch is a crumb the others left. When it is
   * one batch's worth, that one takes it all.
   */
  let left = tests.reduce((sum, test) => sum + seconds(test), 0);
  const share = () => {
    const batches = Math.round(left / aim);
    return batches > 1 ? left / batches : Number.POSITIVE_INFINITY;
  };
  let each = share();
  const batches: Test[][] = [];
  let batch: Test[] = [];
  let held = 0;
  for (const [i, test] of tests.entries()) {
    batch.push(test);
    held += seconds(test);
    const next = tests[i + 1];
    const enough = next !== undefined && caseOf(next) !== caseOf(test) ? each * 0.7 : each;
    if (next === undefined || held >= enough) {
      batches.push(batch);
      batch = [];
      left -= held;
      each = share();
      held = 0;
    }
  }
  return batches;
}

/** `tests` in batches, those that need the most workers first, then the longest first. */
export function batchesOf(
  tests: readonly Test[],
  times: Times = new Map(),
  aim: number = BATCH_SECONDS,
): Batch[] {
  const together = new Map<string, Test[]>();
  const alone: Test[][] = [];
  for (const test of tests) {
    const key = shares(test);
    const group = key === undefined ? undefined : together.get(key);
    if (key === undefined) alone.push([test]);
    else if (group === undefined) together.set(key, [test]);
    else group.push(test);
  }
  const seconds = (test: Test) => times.get(test.name) ?? UNKNOWN_SECONDS;
  return [...alone, ...[...together.values()].flatMap((group) => cut(group, seconds, aim))]
    .map((batch) => ({
      tests: batch,
      seconds: batch.reduce((sum, test) => sum + seconds(test), 0),
      slots: batch[0]?.slots ?? 1,
    }))
    .sort((a, b) => b.slots - a.slots || b.seconds - a.seconds);
}

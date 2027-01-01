/**
 * Runs batches of tests (test-batches.ts) so that each test gets a verdict of its own, whatever
 * its neighbours do. In a process of many tests one can take the others down with it, so:
 *
 * - a crash or a hang is the failure of the test it happened in, and the tests after it run in
 *   another process;
 * - a process that fails with no test to blame (a leak found as it exits, a crash between two
 *   tests) has each of its tests run alone, and the one that does it there is the one;
 * - a test that fails among others, but for a hang, is run alone too. It failed either way, but if
 *   it passes there a neighbour left something behind, or it fails now and then: the report says so.
 */
import type { Test } from './ctest-list.ts';
import { ctestPattern } from './ctest-regex.ts';
import type { Batch } from './test-batches.ts';
import { type Ended, outputOf, type ProcessResult, TestRecordError } from './test-process.ts';

export interface Verdict {
  test: Test;
  outcome: 'passed' | 'skipped' | 'failed';
  wall: number;
  cpu?: number;
  /** Of a failure: what happened, and the output that goes with it. */
  why?: string;
  output?: string;
}

/** What starts a process: runProcess, or a stand-in. */
export type Start = (tests: readonly Test[]) => Promise<ProcessResult>;

/** An exit the program chose. Not a signal, nor what Windows has for one: `exit 3221225477`. */
const CHOSEN = /^exit \d{1,3}$/;

/** Whether a program that is no gtest, or no recorder's, passed: as ctest has it. */
const said = (test: Test, { died, hung, output }: ProcessResult) =>
  test.passes.length > 0
    ? !hung &&
      (died === undefined || CHOSEN.test(died)) &&
      test.passes.some((expression) => ctestPattern(expression).test(output))
    : died === undefined;

/** The verdict on a test that had the process to itself: its exit counts, whatever the test said. */
export function verdictAlone(test: Test, result: ProcessResult): Verdict {
  const ended = result.ended.get(test.filter ?? '');
  const { wall, cpu, died, hung, open, output } = result;
  const cost = { wall, ...(cpu === undefined ? {} : { cpu }) };
  // gtest exits 0 when it has no test of that name.
  const unseen =
    test.filter !== undefined && ended === undefined && open === undefined && died === undefined;
  if (said(test, result) && !unseen && open === undefined && ended?.outcome !== 'failed')
    return { test, outcome: ended?.outcome ?? 'passed', ...cost };
  let why = 'failed';
  if (hung) why = `stopped: silent for ${Math.round(wall)} s`;
  else if (open !== undefined) why = died ?? 'ended the process, with exit 0';
  else if (unseen)
    why =
      'exit 0, and it recorded no test: gone since the build listed it (bin/dev build), or its ' +
      'suite is not registered with ulsp_add_test (tests/CMakeLists.txt)';
  else if (ended === undefined) why = died ?? 'printed something else';
  else if (ended.outcome !== 'failed') why = `${died} after the test had ${ended.outcome}`;
  return { test, outcome: 'failed', ...cost, why, output };
}

const LEFT_BEHIND =
  ', and PASSES ALONE: a test before it in its process left something behind (put it back there, ' +
  'or give the suite ISOLATED "<why>" in its CMakeLists.txt), or it fails now and then (run it ' +
  'alone, many times)';

/** `Case` of `Case.Name`: the tests that one set-up serves. */
const caseOf = (test: Test) => (test.filter ?? '').split('.')[0];

export async function runBatch({ tests }: Batch, start: Start): Promise<Verdict[]> {
  const verdicts: Verdict[] = [];
  let rest = tests;
  while (rest.length > 0) {
    const [next] = rest as [Test, ...Test[]];
    if (next.argv.length === 0) {
      const why = 'its program is not built';
      return rest.map((test) => ({ test, outcome: 'failed', wall: 0, why, output: '' }));
    }
    if (rest.length === 1) return [...verdicts, verdictAlone(next, await start([next]))];

    const result = await start(rest);
    const { ended, open, died, hung, wall, output } = result;
    if (ended.size === 0 && open === undefined && died === undefined)
      throw new TestRecordError(
        `${next.suite} ran ${rest.length} tests and recorded none. Fix: register it with ` +
          'ulsp_add_test (tests/CMakeLists.txt), which links the recorder in.',
      );
    const ran = rest.filter(({ filter = '' }) => ended.has(filter));
    const broke = rest.find(({ filter }) => filter === open);
    rest = rest.filter((test) => !ran.includes(test) && test !== broke);

    const failed = ran.filter(({ filter = '' }) => ended.get(filter)?.outcome === 'failed');
    if (broke !== undefined) failed.push(broke);
    for (const test of failed) {
      const end = ended.get(test.filter as string);
      const said = { outcome: 'failed' as const, output: outputOf(output, test.filter as string) };
      if (end === undefined && hung) {
        // Not again alone: a second wait would outlast the CI job that has to name it.
        verdicts.push({ test, ...said, wall, why: 'hung' });
        continue;
      }
      const why = end ? 'failed' : (died ?? 'ended the process, with exit 0');
      const again = verdictAlone(test, await start([test]));
      const alone = again.outcome === 'failed' ? '' : LEFT_BEHIND;
      verdicts.push({ ...again, ...end, ...said, why: why + alone });
    }
    const passed = ran.filter((test) => !failed.includes(test));
    // gtest's own exit after a failure is 1, once every test ran.
    const ending = failed.length > 0 ? 'exit 1' : undefined;
    if (broke !== undefined || (died === ending && rest.length === 0)) {
      for (const test of passed)
        verdicts.push({ test, ...(ended.get(test.filter as string) as Ended) });
      continue;
    }

    // It died between two tests, setting up the next suite, or as it ended: any of these did it.
    const suspects = [...passed, ...rest.slice(0, 1)];
    let found = false;
    for (const test of suspects) {
      const own = await start([test]);
      const verdict = verdictAlone(test, own);
      verdicts.push(verdict);
      if (verdict.outcome !== 'failed') continue;
      found = true;
      // It never began: its suite's set-up is what fails, and so for all of that suite.
      if (own.open === undefined && own.ended.size === 0)
        for (const other of rest.filter((other) => caseOf(other) === caseOf(test)).slice(1))
          verdicts.push({ ...verdict, test: other, wall: 0, cpu: 0 });
    }
    const judged = new Set(verdicts.map(({ test }) => test));
    rest = rest.filter((test) => !judged.has(test));
    const last = verdicts.at(-1);
    if (!found && last !== undefined && last.outcome !== 'failed') {
      last.outcome = 'failed';
      last.why =
        `${died ?? 'exit 0 before every test ran'} with ${suspects.length} tests in one process, ` +
        'in none of them, and each passes alone';
      last.output = output.split('\n').slice(-60).join('\n');
    }
  }
  return verdicts;
}

/**
 * Runs `batches`, as many at once as `workers` allows, and hands each verdict to `report` as it
 * comes. The next one is the first in order that fits the free workers; one that wants more than
 * there are gets them all.
 */
export async function runBatches(
  batches: readonly Batch[],
  workers: number,
  start: Start,
  report: (verdicts: Verdict[], batch: Batch) => void,
): Promise<void> {
  const waiting = [...batches];
  let free = workers;
  let error: unknown;
  await new Promise<void>((done, failed) => {
    const fill = () => {
      if (waiting.length === 0 && free === workers)
        return error === undefined ? done() : failed(error);
      for (;;) {
        const at = waiting.findIndex(({ slots }) => Math.min(slots, workers) <= free);
        if (at < 0) return;
        const [batch] = waiting.splice(at, 1) as [Batch];
        const slots = Math.min(batch.slots, workers);
        free -= slots;
        runBatch(batch, start)
          .then((verdicts) => report(verdicts, batch))
          .catch((reason) => {
            // The run is lost: nothing more starts, and nothing is left running.
            error ??= reason;
            waiting.length = 0;
          })
          .finally(() => {
            free += slots;
            fill();
          });
      }
    };
    fill();
  });
}

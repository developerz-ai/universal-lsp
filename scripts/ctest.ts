#!/usr/bin/env bun
/**
 * Runs the tests CTest lists, neighbours of one suite in one process (lib/test-batches.ts). A
 * suite's start costs more than most of its tests: a process each was 3,546 s of work where the
 * tests were a quarter of it. The gate, CI and bin/dev run their tests here; `ctest` itself still
 * runs the same list, a process a test.
 *
 *   bun run scripts/ctest.ts --preset dev [-R|-E|-L|-LE <regex>]… [-j <workers>]
 *   bun run scripts/ctest.ts --preset dev --rerun-failed
 *   bun run scripts/ctest.ts --preset dev --shuffle 3
 *
 * Every test keeps its own verdict (lib/test-runner.ts) and its own cost: the run is written to
 * `build/<preset>/Testing/run.json` when it passed, for scripts/test-budget.ts, and the seconds of
 * each test to `times.json` beside it, by which the next run cuts its batches.
 *
 * `--shuffle <n>` is the proof that the tests of a process do not lean on each other: every suite
 * that shares one, whole, in `n` other orders.
 */
import { availableParallelism } from 'node:os';
import { join } from 'node:path';

import { cli, usageExit } from './lib/cli.ts';
import {
  alternativesOf,
  CtestListError,
  ctestList,
  listedTests,
  type Test,
  testsOf,
} from './lib/ctest-list.ts';
import { CtestRegexError, ctestPattern, unreadable } from './lib/ctest-regex.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step, warn } from './lib/log.ts';
import { PresetError, testPreset } from './lib/presets.ts';
import { COSTS, costLane, parseCosts } from './lib/suite-shards.ts';
import { batchesOf, type Times } from './lib/test-batches.ts';
import { runProcess, TestRecordError } from './lib/test-process.ts';
import { failedOf, finishRun, startRun, TestRunError, testTimes } from './lib/test-run.ts';
import { runBatches, type Verdict } from './lib/test-runner.ts';

const USAGE =
  'bun run scripts/ctest.ts --preset <name> [-R|-E|-L|-LE <regex>]… [-j <workers>] ' +
  '[--rerun-failed | --shuffle <orders>]';
const SELECT = ['-R', '-E', '-L', '-LE'];

/** Seconds from which a test that passed is named, with what it took: the budget is 10 of CPU. */
const SLOW_SECONDS = 5;

/** What to type, before its regex, to run some tests of `preset`. */
const COMMANDS: Record<string, string> = {
  dev: 'bin/dev test',
  asan: 'bin/dev asan',
  tsan: 'bin/dev tsan',
};

const count = (n: number, one: string) =>
  `${n} ${one}${n === 1 ? '' : one.endsWith('s') ? 'es' : 's'}`;

/** What each test took here last time; else its share of what its suite takes in CI. */
async function expected(build: string, preset: string, tests: readonly Test[]): Promise<Times> {
  const times = testTimes(build);
  const lane = costLane(preset, process.platform);
  const table = (await Bun.file(`${REPO_ROOT}/${COSTS}`).json()) as Record<string, unknown>;
  const costs = parseCosts(table[lane], `${COSTS} (${lane})`);
  const sizes = Map.groupBy(tests, ({ suite }) => suite);
  for (const { name, suite } of tests) {
    const cost = costs[suite];
    if (!times.has(name) && cost !== undefined)
      times.set(name, cost / (sizes.get(suite)?.length ?? 1));
  }
  return times;
}

/** Prints a suite when its last test is in, and a failure or a slow test at once. */
function reporter(tests: readonly Test[], note = '') {
  const suites = new Map(
    [...Map.groupBy(tests, ({ suite }) => suite)].map(([suite, { length }]) => [
      suite,
      { left: length, tests: length, seconds: 0, processes: 0, failed: 0 },
    ]),
  );
  return (verdicts: readonly Verdict[]) => {
    for (const { test, outcome, wall, cpu, why, output = '' } of verdicts) {
      const suite = suites.get(test.suite);
      if (suite === undefined)
        throw new Error(`a verdict on ${test.name}, which was not asked for`);
      suite.left--;
      suite.seconds += wall;
      if (outcome !== 'failed') {
        const burned = cpu === undefined ? '' : `, ${cpu.toFixed(1)} s of CPU`;
        if (wall > SLOW_SECONDS) warn(`slow: ${test.name} took ${wall.toFixed(1)} s${burned}`);
        continue;
      }
      suite.failed++;
      fail(`test ${test.name}: ${why}${note}`);
      for (const line of output.trimEnd().split('\n')) console.error(`   ${line}`);
    }
    const suite = suites.get(verdicts[0]?.test.suite ?? '');
    if (suite === undefined) return;
    suite.processes++;
    if (suite.left === 0 && suite.failed === 0)
      ok(
        `${verdicts[0]?.test.suite}: ${count(suite.tests, 'test')}, ${suite.seconds.toFixed(1)} s ` +
          `in ${count(suite.processes, 'process')}`,
      );
  };
}

/** The first branch of `regex`, where it has several, that none of `tests` is there for. */
function deadBranch(regex: string, tests: readonly Test[]): string | undefined {
  const branches = alternativesOf(regex);
  return branches.find((branch) => {
    const one = ctestPattern(branch);
    return branches.length > 1 && !tests.some(({ name }) => one.test(name));
  });
}

async function main(): Promise<number> {
  const { values, switches } = cli({
    usage: USAGE,
    about: 'Run the tests ctest lists, those of one suite in as few processes as they need.',
    switches: ['--rerun-failed'],
    valued: ['--preset', '-j', '--shuffle', ...SELECT],
  });
  const number = (flag: string) => {
    const value = values[flag];
    if (value !== undefined && !/^[1-9]\d*$/.test(value))
      usageExit(`${flag} '${value}' is not a positive number`, USAGE);
    return value === undefined ? undefined : Number(value);
  };
  const name = values['--preset'];
  if (name === undefined) usageExit('--preset names the build tree, and is missing', USAGE);
  const preset = await testPreset(name);
  const workers =
    number('-j') ??
    preset.jobs ??
    (Number(process.env.CTEST_PARALLEL_LEVEL) || availableParallelism());
  const orders = number('--shuffle');
  const build = join(REPO_ROOT, 'build', preset.tree);

  const select = SELECT.flatMap((flag) => (values[flag] === undefined ? [] : [flag, values[flag]]));
  for (const flag of SELECT) {
    const why = unreadable(values[flag] ?? '');
    if (why !== undefined) usageExit(`${flag}: ${why}`, USAGE);
  }
  const rerun = switches.has('--rerun-failed');
  if (rerun && (select.length > 0 || orders !== undefined))
    usageExit('--rerun-failed selects by itself', USAGE);
  const listed = testsOf(listedTests(await ctestList(['--preset', name, ...select])));
  const tests = rerun ? failedOf(build, listed) : listed;
  if (rerun && tests.length === 0) {
    ok('no test failed in the last run: nothing to run again');
    return 0;
  }
  if (tests.length === 0) {
    fail(`ctest lists no test of ${['--preset', name, ...select].join(' ')}. Built? bin/dev build`);
    return 1;
  }
  if (values['-R'] !== undefined && select.length === 2) {
    const dead = deadBranch(values['-R'], tests);
    if (dead !== undefined) {
      fail(
        `no test matches '${dead}', a part of '${values['-R']}': what it names would not have run`,
      );
      return 1;
    }
  }
  const times = await expected(build, preset.tree, tests);

  const verdicts: Verdict[] = [];
  const began = performance.now();
  let processes = 0;
  const started = (flags: string[]) => (batch: readonly Test[]) => {
    processes++;
    return runProcess(batch, preset.environment, flags);
  };
  if (orders === undefined) {
    const batches = batchesOf(tests, times);
    step(
      `${count(tests.length, 'test')} in ${count(batches.length, 'process')}, ${workers} at once`,
    );
    startRun(build);
    const report = reporter(tests);
    await runBatches(batches, workers, started([]), (done) => {
      verdicts.push(...done);
      report(done);
    });
    finishRun(build, verdicts);
  } else {
    const shared = batchesOf(tests, times, Number.POSITIVE_INFINITY).filter(
      (batch) => batch.tests.length > 1,
    );
    if (shared.length === 0) {
      fail('--shuffle: each of these tests has a process of its own, so none leans on another');
      return 1;
    }
    for (let seed = 1; seed <= orders; seed++) {
      step(`${count(shared.length, 'suite')}, each whole in one process, in order ${seed}`);
      const report = reporter(
        shared.flatMap((batch) => batch.tests),
        ` (--gtest_shuffle --gtest_random_seed=${seed})`,
      );
      const flags = ['--gtest_shuffle', `--gtest_random_seed=${seed}`];
      await runBatches(shared, workers, started(flags), (done) => {
        verdicts.push(...done);
        report(done);
      });
    }
  }

  const failed = verdicts.filter(({ outcome }) => outcome === 'failed');
  const work = verdicts.reduce((sum, { wall }) => sum + wall, 0);
  const summary =
    `in ${((performance.now() - began) / 1000).toFixed(0)} s: ${work.toFixed(0)} s of tests in ` +
    count(processes, 'process');
  if (failed.length === 0) {
    const skipped = verdicts.filter(({ outcome }) => outcome === 'skipped').length;
    ok(
      `${count(verdicts.length, 'test')} passed${skipped > 0 ? `, ${skipped} of them skipped,` : ''} ${summary}`,
    );
    return 0;
  }
  fail(`${failed.length} of ${count(verdicts.length, 'test')} failed ${summary}`);
  for (const { test } of failed) console.error(`   ${test.name}`);
  const script = `bun run scripts/ctest.ts --preset ${name}`;
  if (orders !== undefined) {
    // Alone they may well pass, and a shuffle leaves no run behind to take them from.
    const suites = [...new Set(failed.map(({ test }) => test.suite))].sort().join('|');
    console.error(`Again, in the same orders: ${script} --shuffle ${orders} -R '^(${suites})\\.'`);
    return 1;
  }
  const pattern = `^${failed[0]?.test.name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}`;
  const again = COMMANDS[name];
  console.error(`One of them alone: ${again ?? `${script} -R`} '${pattern}'`);
  console.error(`All of them: ${again ?? script} --rerun-failed`);
  return 1;
}

try {
  process.exit(await main());
} catch (error) {
  const known = [CtestListError, CtestRegexError, PresetError, TestRecordError, TestRunError].some(
    (type) => error instanceof type,
  );
  if (!known) throw error;
  fail((error as Error).message);
  process.exit(1);
}

#!/usr/bin/env bun
/**
 * An index updated in place against a fresh one, from many more seeds than the suite has: 40 of
 * 18,000 runs failed in 1.6, and none of them in the suite's own dozen (#560). The deep run asks
 * (scripts/lib/deep.ts), of the dev build.
 *
 *   bun run scripts/random-saves.ts [--part <index>/<total>]
 *
 * tests/analysis/random_saves_test.cpp widens its ranges of seeds when ULSP_RANDOM_SAVES=deep is
 * set where its program starts. So the program itself is run, a gtest shard for each worker: ctest
 * lists the tests of a build that had no such variable. One that has no more tests with it than
 * without would pass here and prove nothing: that is refused.
 */
import { existsSync } from 'node:fs';

import { cli } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { RANDOM_SAVES } from './lib/deep.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { planWorkers } from './lib/mem-budget.ts';
import { partArg } from './lib/part.ts';
import type { Shard } from './lib/suite-shards.ts';

const PROGRAM = `build/dev/tests/analysis/${RANDOM_SAVES}`;
const VARIABLE = 'ULSP_RANDOM_SAVES';

/** Runs the part of the tests that `program` has with the variable set; returns the exit code. */
export async function randomSaves(program: string, part: Shard, workers: number): Promise<number> {
  const start = (seeds: string, argv: string[], env: Record<string, string> = {}) =>
    run([program, ...argv], REPO_ROOT, { ...process.env, ...env, [VARIABLE]: seeds });
  const tests = async (seeds: string) => {
    const listed = await start(seeds, ['--gtest_list_tests']);
    if (listed.code !== 0)
      throw new Error(`${program} --gtest_list_tests exited ${listed.code}: ${listed.stderr}`);
    return listed.stdout.split('\n').filter((line) => line.startsWith('  ')).length;
  };
  const [suite, all] = [await tests(''), await tests('deep')];
  if (all <= suite) {
    fail(
      `${VARIABLE}=deep gives ${program} ${all} tests, and without it it has ${suite}: nothing here ` +
        'is more than the suite has run. Fix: tests/analysis/random_saves_test.cpp has to read it ' +
        'where it makes its ranges of seeds',
    );
    return 1;
  }

  const total = part.total * workers;
  step(`${all} tests, where the suite has ${suite}; part ${part.index}/${part.total} of them`);
  const codes = await Promise.all(
    Array.from({ length: workers }, async (_, worker) => {
      const index = (part.index - 1) * workers + worker;
      const result = await start('deep', ['--gtest_brief=1'], {
        GTEST_TOTAL_SHARDS: String(total),
        GTEST_SHARD_INDEX: String(index),
      });
      if (result.code === 0) ok(`shard ${index + 1}/${total}`);
      else {
        console.error(`${result.stdout}${result.stderr}`.trimEnd());
        fail(`shard ${index + 1}/${total} exited ${result.code}`);
      }
      return result.code;
    }),
  );
  if (codes.every((code) => code === 0)) return 0;
  console.error(`One of them alone: ${VARIABLE}=deep ${program} --gtest_filter='<its name>'`);
  return 1;
}

if (import.meta.main) {
  const usage = 'bun run scripts/random-saves.ts [--part <index>/<total>]';
  const { values } = cli({
    usage,
    about: 'The random saves of tests/analysis, from many more seeds than the suite has.',
    valued: ['--part'],
  });
  const part = partArg(values['--part'], usage);
  if (!existsSync(`${REPO_ROOT}/${PROGRAM}`)) {
    fail(`${PROGRAM} is not built. Fix: cmake --build --preset dev --target ${RANDOM_SAVES}`);
    process.exit(2);
  }
  process.exit(await randomSaves(`${REPO_ROOT}/${PROGRAM}`, part, planWorkers().ctest));
}

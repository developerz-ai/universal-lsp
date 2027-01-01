#!/usr/bin/env bun
/**
 * An index updated in place against a fresh one, from many more seeds than the suite has: 40 of
 * 18,000 runs failed in 1.6, and none of them in the suite's own dozen (#560). The deep run asks
 * (scripts/lib/deep.ts), of the dev build.
 *
 *   bun run scripts/random-saves.ts [--part <index>/<total>]
 *
 * tests/analysis/random_saves_test.cpp takes more seeds in each of its tests when
 * ULSP_RANDOM_SAVES=deep is set, and prints how many (random_seeds.hpp). The program itself is run, by
 * gtest shards. A shard in which no test took more would pass here and prove nothing: that is refused.
 */
import { existsSync } from 'node:fs';

import { cli, usageExit } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { RANDOM_SAVES } from './lib/deep.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { planWorkers } from './lib/mem-budget.ts';
import { partArg, partOf } from './lib/part.ts';
import { runPool } from './lib/pool.ts';
import type { Shard } from './lib/suite-shards.ts';

const PROGRAM = `build/dev/tests/analysis/${RANDOM_SAVES}`;
const VARIABLE = 'ULSP_RANDOM_SAVES';
/**
 * Into how many shards the tests go, on every machine: a part is some of these. By the workers of the
 * machine it was, and then two parts on a machine of four and one of two left a fourth of the tests to
 * nobody, both of them green.
 */
export const SHARDS = 16;

/**
 * Runs the part of the tests that `program` has with the variable set, `workers` shards at once;
 * returns the exit code.
 */
export async function randomSaves(program: string, part: Shard, workers: number): Promise<number> {
  const mine = partOf([...Array(SHARDS).keys()], part);
  step(`part ${part.index}/${part.total}: ${mine.length} of ${SHARDS} shards, ${workers} at once`);
  const codes = await runPool(mine, workers, (index) => shardOf(program, index));
  if (codes.every((code) => code === 0)) return 0;
  console.error(`One of them alone: ${VARIABLE}=deep ${program} --gtest_filter='<its name>'`);
  return 1;
}

/** Runs one of the shards, says how it went, and returns its exit code. */
async function shardOf(program: string, index: number): Promise<number> {
  const result = await run([program, '--gtest_brief=1'], REPO_ROOT, {
    ...process.env,
    [VARIABLE]: 'deep',
    GTEST_TOTAL_SHARDS: String(SHARDS),
    GTEST_SHARD_INDEX: String(index),
  });
  const shard = `shard ${index + 1}/${SHARDS}`;
  const more = [...result.stdout.matchAll(/^\[ SEEDS {4}\] (\d+) more$/gm)];
  const seeds = more.reduce((sum, [, count]) => sum + Number(count), 0);
  if (result.code !== 0) {
    console.error(`${result.stdout}${result.stderr}`.trimEnd());
    fail(`${shard} exited ${result.code}`);
  } else if (seeds === 0) {
    fail(
      `${shard}: no test took a seed more for ${VARIABLE}=deep, so this proves nothing. ` +
        'Fix: tests/analysis/random_seeds.hpp has to widen the ranges, and say by how many',
    );
    return 1;
  } else ok(`${shard}: ${seeds} seeds more than the suite has`);
  return result.code;
}

if (import.meta.main) {
  const usage = 'bun run scripts/random-saves.ts [--part <index>/<total>]';
  const { values } = cli({
    usage,
    about: 'The random saves of tests/analysis, from many more seeds than the suite has.',
    valued: ['--part'],
  });
  const part = partArg(values['--part'], usage);
  if (part.total > SHARDS)
    usageExit(
      `--part ${values['--part']}: there are ${SHARDS} shards, so a part would have none`,
      usage,
    );
  if (!existsSync(`${REPO_ROOT}/${PROGRAM}`)) {
    fail(`${PROGRAM} is not built. Fix: cmake --build --preset dev --target ${RANDOM_SAVES}`);
    process.exit(2);
  }
  process.exit(await randomSaves(`${REPO_ROOT}/${PROGRAM}`, part, planWorkers().ctest));
}

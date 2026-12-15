#!/usr/bin/env bun
/**
 * One ASan + UBSan shard of CI, by test binary (scripts/lib/asan-shards.ts):
 *
 *   bun run scripts/asan-shard.ts build 2/6   build what shard 2 of 6 runs
 *   bun run scripts/asan-shard.ts test 2/6    run it, after checking every suite registered
 *   bun run scripts/asan-shard.ts plan 6      print which suites each of 6 shards owns
 *
 * It needs a configured tree (`cmake --preset asan`). The build and test
 * commands are the local gate's own (`asan-build`, `asan-test` in
 * scripts/lib/gate.ts) with the shard's targets and filter appended, so shard
 * 1/1 is exactly what `bin/check` runs.
 */
import { Glob } from 'bun';

import {
  AsanShardError,
  discoveredTargets,
  listedTests,
  listingProblems,
  parseCosts,
  parseShard,
  partition,
  type Selection,
  selection,
  shardArgv,
} from './lib/asan-shards.ts';
import { cli, usageExit } from './lib/cli.ts';
import { attach, run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { lockTree } from './lib/tree-lock.ts';

const USAGE = 'bun run scripts/asan-shard.ts build|test <index>/<total> | plan <total>';
const TREE = 'asan';
const COSTS = 'scripts/lib/asan-costs.json';

async function groups(total: number): Promise<string[][]> {
  const tests = `${REPO_ROOT}/build/${TREE}/tests`;
  const files = [...new Glob('**/CTestTestfile.cmake').scanSync({ cwd: tests })];
  const texts = await Promise.all(files.map((file) => Bun.file(`${tests}/${file}`).text()));
  const targets = discoveredTargets(texts);
  if (targets.length === 0) {
    throw new AsanShardError(
      `build/${TREE}/tests registers no gtest suite. Fix: configure it first: cmake --preset ${TREE}`,
    );
  }
  const costs = parseCosts(await Bun.file(`${REPO_ROOT}/${COSTS}`).json(), COSTS);
  return partition(targets, costs, total);
}

async function build(chosen: Selection, fds: number[]): Promise<number> {
  step(
    chosen.build.length > 0
      ? `building ${chosen.build.length} suite(s)`
      : 'building every target (the whole-tree shard)',
  );
  return attach(shardArgv(chosen).build, REPO_ROOT, fds);
}

async function test(chosen: Selection, fds: number[]): Promise<number> {
  const argv = shardArgv(chosen).test;
  const listing = await run([...argv, '-N'], REPO_ROOT, undefined, undefined, fds);
  if (listing.code !== 0) {
    throw new AsanShardError(`\`${argv.join(' ')} -N\` exited ${listing.code}:\n${listing.stderr}`);
  }
  const listed = listedTests(listing.stdout);
  const problems = listingProblems(listed, chosen.owns);
  if (problems.length > 0) {
    throw new AsanShardError(
      `this shard would skip tests:\n   ${problems.join('\n   ')}\n` +
        'Fix: build the shard first (asan-shard.ts build); a suite with no test at all is removed.',
    );
  }
  step(
    `${listed.length} test(s) of ${chosen.owns.length} owned suite(s) and whatever no shard owns`,
  );
  return attach(argv, REPO_ROOT, fds);
}

const { args } = cli({
  usage: USAGE,
  about: 'Build or run one ASan + UBSan CI shard.',
  args: [2, 2],
});
const [command = '', spec = ''] = args;
try {
  if (command === 'plan') {
    if (!/^[1-9]\d*$/.test(spec)) usageExit(`'${spec}' is not a shard count`, USAGE);
    for (const [i, group] of (await groups(Number(spec))).entries()) {
      console.log(
        `${i + 1}/${spec}${i === 0 ? ' (+ everything unowned)' : ''}: ${group.join(' ')}`,
      );
    }
    process.exit(0);
  }
  if (command !== 'build' && command !== 'test') usageExit(`unknown command '${command}'`, USAGE);
  const shard = parseShard(spec);
  using held = await lockTree(TREE, `asan-shard.ts ${command}`);
  const chosen = selection(await groups(shard.total), shard);
  const code = await (command === 'build' ? build : test)(chosen, held.fds);
  if (code === 0) ok(`ASan shard ${spec}: ${command} done`);
  process.exit(code);
} catch (error) {
  if (!(error instanceof AsanShardError)) throw error;
  fail(error.message);
  process.exit(1);
}

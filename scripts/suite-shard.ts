#!/usr/bin/env bun
/**
 * One shard of a suite CI splits, by test binary (scripts/lib/suite-shards.ts):
 *
 *   bun run scripts/suite-shard.ts build asan 2/5   build what shard 2 of 5 runs
 *   bun run scripts/suite-shard.ts test asan 2/5    run it, after checking every suite registered
 *   bun run scripts/suite-shard.ts plan asan 5      print which suites each of 5 shards owns
 *   bun run scripts/suite-shard.ts part asan 2/5    compile shard 2's part of what several need
 *   bun run scripts/suite-shard.ts own asan 2/5     compile what only shard 2 needs
 *
 * The last two come before `build` on a push that has most of the tree to compile again
 * (scripts/lib/shared-objects.ts): between them and it the shards hand their parts to each other.
 *
 * It needs a configured tree (`cmake --preset asan`, or `dev`). The build and test commands are
 * the local gate's own (scripts/lib/gate.ts) with the shard's targets and filter appended, so
 * shard 1/1 is exactly what `bin/check` runs.
 *
 *   --platform     only the suites that can answer differently off Linux (platformNeutral), as
 *                  the macOS and Windows cells of a pull request run them
 *   --keep-going   build on past an error: one run of a dear runner names every one
 */
import { Glob } from 'bun';

import { buildGraph, defaultOutputs, objectsOf, targetOf } from './lib/build-graph.ts';
import { cli, usageExit } from './lib/cli.ts';
import { attach } from './lib/cmd.ts';
import { CtestListError, ctestList, listedTests } from './lib/ctest-list.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { type Deal, dealShared } from './lib/shared-objects.ts';
import {
  batched,
  COMPILE_SECONDS,
  COSTS,
  costLane,
  discoveredTargets,
  listingProblems,
  parseCosts,
  parseShard,
  partition,
  platformNeutral,
  type Selection,
  SHARDED_TREES,
  type ShardedTree,
  SuiteShardError,
  selection,
  shardArgv,
  UNMEASURED_COST,
} from './lib/suite-shards.ts';
import { lockTree } from './lib/tree-lock.ts';

const USAGE =
  'bun run scripts/suite-shard.ts part|own|build|test <dev|asan> <index>/<total> [--platform] [--keep-going] | plan <dev|asan> <total> [--platform]';

interface Plan {
  groups: string[][];
  outputs: string[];
  later: string[];
  /** Who compiles which object first. */
  deal: Deal;
}

async function planned(tree: ShardedTree, total: number, platform: boolean): Promise<Plan> {
  const root = `${REPO_ROOT}/build/${tree}`;
  const files = [...new Glob('**/CTestTestfile.cmake').scanSync({ cwd: `${root}/tests` })];
  const texts = await Promise.all(files.map((file) => Bun.file(`${root}/tests/${file}`).text()));
  const targets = discoveredTargets(texts);
  if (targets.length === 0) {
    throw new SuiteShardError(
      `build/${tree}/tests registers no gtest suite. Fix: configure it first: cmake --preset ${tree}`,
    );
  }
  const graph = buildGraph(await Bun.file(`${root}/build.ninja`).text());
  const outputs = defaultOutputs(graph);
  const table = (await Bun.file(`${REPO_ROOT}/${COSTS}`).json()) as Record<string, unknown>;
  const lane = costLane(tree, process.platform);
  const costs = parseCosts(table[lane], `${COSTS} (${lane})`);

  const later = platform ? targets.filter(platformNeutral) : [];
  const suites = targets
    .filter((name) => !later.includes(name))
    .map((name) => {
      const output = outputs.find((path) => targetOf(path) === name);
      if (output === undefined)
        throw new SuiteShardError(
          `${name}: ctest runs it and build/${tree}/build.ninja does not build it`,
        );
      return { name, seconds: costs[name] ?? UNMEASURED_COST, objects: objectsOf(graph, output) };
    });
  const rest = outputs.filter((output) => !targets.includes(targetOf(output)));
  const compiled = new Set(rest.flatMap((output) => [...objectsOf(graph, output)]));
  const groups = partition(suites, total, compiled);
  const needs = groups.map((group, i) => {
    const mine = suites.filter(({ name }) => group.includes(name));
    return {
      seconds: mine.reduce((sum, { seconds }) => sum + seconds, 0),
      objects: new Set([
        ...(i === 0 ? compiled : []),
        ...mine.flatMap(({ objects }) => [...objects]),
      ]),
    };
  });
  return { groups, outputs, later, deal: dealShared(needs, COMPILE_SECONDS[lane]) };
}

/** Compiles `objects` and links nothing. Past an error: the other shards wait for the rest. */
async function compile(tree: ShardedTree, objects: readonly string[], fds: number[]) {
  step(`compiling ${objects.length} object(s)`);
  let code = 0;
  for (const targets of batched(objects, process.platform)) {
    const argv = shardArgv(tree, { build: targets, owns: [], ctest: [] }).build;
    code = (await attach([...argv, '--', '-k', '0'], REPO_ROOT, fds)) || code;
  }
  return code;
}

async function build(tree: ShardedTree, chosen: Selection, keepGoing: boolean, fds: number[]) {
  if (chosen.build?.length === 0) return 0;
  step(
    chosen.build === undefined
      ? 'building every target'
      : `building ${chosen.build.length} target(s) for ${chosen.owns.length} suite(s)`,
  );
  const argv = shardArgv(tree, chosen).build;
  return attach(keepGoing ? [...argv, '--', '-k', '0'] : argv, REPO_ROOT, fds);
}

async function test(tree: ShardedTree, chosen: Selection, fds: number[]) {
  if (chosen.owns.length === 0 && chosen.build?.length === 0) return 0;
  const listed = listedTests(await ctestList(['--preset', tree, ...chosen.ctest], fds));
  const problems = listingProblems(listed, chosen.owns);
  if (problems.length > 0) {
    throw new SuiteShardError(
      `this shard would skip tests:\n   ${problems.join('\n   ')}\n` +
        'Fix: build the shard first (suite-shard.ts build); a suite with no test at all is removed.',
    );
  }
  step(
    `${listed.length} test(s) of ${chosen.owns.length} owned suite(s) and whatever no shard owns`,
  );
  return attach(shardArgv(tree, chosen).test, REPO_ROOT, fds);
}

const { args, switches } = cli({
  usage: USAGE,
  about: 'Build or run one shard of a suite CI splits by test binary.',
  switches: ['--platform', '--keep-going'],
  args: [3, 3],
});
const [command = '', tree = '', spec = ''] = args;
const platform = switches.has('--platform');
const isTree = (name: string): name is ShardedTree => Object.hasOwn(SHARDED_TREES, name);
try {
  if (!isTree(tree)) usageExit(`no suite of '${tree}' is split`, USAGE);
  if (command === 'plan') {
    if (!/^[1-9]\d*$/.test(spec)) usageExit(`'${spec}' is not a shard count`, USAGE);
    const { groups, later } = await planned(tree, Number(spec), platform);
    for (const [i, group] of groups.entries()) {
      console.log(
        `${i + 1}/${spec}${i === 0 ? ' (+ everything unowned)' : ''}: ${group.join(' ')}`,
      );
    }
    if (later.length > 0) console.log(`left to the run on main: ${later.join(' ')}`);
    process.exit(0);
  }
  if (!['part', 'own', 'build', 'test'].includes(command))
    usageExit(`unknown command '${command}'`, USAGE);
  const shard = parseShard(spec);
  using held = await lockTree(tree, `suite-shard.ts ${command}`);
  const { groups, outputs, later, deal } = await planned(tree, shard.total, platform);
  const chosen = selection(groups, shard, outputs, later);
  const code = await (command === 'build'
    ? build(tree, chosen, switches.has('--keep-going'), held.fds)
    : command === 'test'
      ? test(tree, chosen, held.fds)
      : compile(tree, deal[command === 'part' ? 'parts' : 'own'][shard.index - 1] ?? [], held.fds));
  if (code === 0) ok(`${tree} shard ${spec}: ${command} done`);
  process.exit(code);
} catch (error) {
  if (!(error instanceof SuiteShardError || error instanceof CtestListError)) throw error;
  fail(error.message);
  process.exit(1);
}

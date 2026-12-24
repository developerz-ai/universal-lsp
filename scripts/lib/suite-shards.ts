/**
 * How CI splits a suite across jobs: by TEST BINARY, not by test. One planner for the lanes
 * that do: the dev suite, ASan + UBSan, and the macOS and Windows cells.
 *
 * WHY BY BINARY: a job that runs a slice of the tests of every binary compiles and links them
 * all. One that owns whole binaries builds those, and what they are made from.
 *
 * WHAT A SHARD COSTS is its tests and every object it compiles, and most of those are the
 * engine's own, compiled again in each shard that needs them. So the plan reads what each
 * binary is made from (build-graph.ts) and puts together the suites that need the same: a shard
 * of analysis suites compiles none of the index, the installer or the daemon.
 *
 * Shard 1 is the shard of everything else: it builds whatever `cmake --build` would, less the
 * suites other shards own (benches and fuzz targets included), and runs every test NO OTHER
 * shard claims, by exclusion. A test this file does not understand (a bare add_test, a suite
 * added a minute ago, one missing from the costs) therefore still runs, there: the shards cover
 * the suite by construction, not by a list somebody keeps.
 *
 * Pure: the plan is a function of the configured tree, the costs and the shard count, so every
 * shard of one commit computes the same one.
 */
import { targetOf } from './build-graph.ts';
import { GATE_STEPS } from './gate.ts';

export class SuiteShardError extends Error {}

export interface Shard {
  /** 1-based. */
  index: number;
  total: number;
}

/**
 * Seconds of CPU one C++ object is planned at: about half of what compiling one takes (measured
 * 2.0 s on macOS, 3.2 in the dev tree, 3.5 on Windows, 5.0 under ASan), because a push compiles
 * anything from none of a shard's objects to most of them.
 */
export const OBJECT_SECONDS = 2;

/** A suite the costs do not name yet: about twice the median of those they do (1.4 s). */
export const UNMEASURED_COST = 3;

/**
 * Suites under tests/analysis and tests/plugins whose code asks which system it runs on, or
 * depends on it: the stack a thread gets, the clock a CPU budget reads. Give those a suite of
 * their own: a pull request's cells run and compile what is beside them too. Guard:
 * scripts/ci-portability.test.ts.
 */
export const PLATFORM_SUITES = [
  'analysis_robustness_test',
  'analysis_routes_budget_test',
  'analysis_types_limits_test',
];

/**
 * A suite that says the same on every OS: how source text is parsed, resolved and typed. A pull
 * request's macOS and Windows cells leave these out, and the run on main has them.
 */
export const platformNeutral = (target: string) =>
  /^(?:analysis|plugins)_/.test(target) && !PLATFORM_SUITES.includes(target);

/** `2/6` → { index: 2, total: 6 }. */
export function parseShard(text: string): Shard {
  const m = /^([1-9]\d*)\/([1-9]\d*)$/.exec(text);
  const shard = { index: Number(m?.[1]), total: Number(m?.[2]) };
  if (!m || shard.index > shard.total) {
    throw new SuiteShardError(`shard '${text}': expected <index>/<total>, 1-based, e.g. 2/6`);
  }
  return shard;
}

/**
 * The gtest binaries a configured tree registers, sorted: gtest_discover_tests
 * (tests/CMakeLists.txt) includes `<target>[1]_include.cmake` (CMake 4.4 and
 * older) or `<target>_<8 hex>_include.cmake` (4.5 on) from the directory's
 * CTestTestfile.cmake, written at configure time. `testfiles` is the text of
 * each of those files.
 */
export function discoveredTargets(testfiles: string[]): string[] {
  const targets = new Set<string>();
  for (const text of testfiles) {
    for (const [, target = ''] of text.matchAll(
      /\/([^/"]+?)(?:\[1\]|_[0-9a-f]{8})_include\.cmake"\)/g,
    )) {
      // The name goes into a ctest regex and onto ninja's command line as written.
      if (!/^\w+$/.test(target)) {
        throw new SuiteShardError(
          `test target '${target}' is not letters, digits and underscores. Fix: rename it, or ` +
            'escape target names in scripts/lib/suite-shards.ts',
        );
      }
      targets.add(target);
    }
  }
  return [...targets].sort();
}

/** One lane's `costs`, as read from scripts/lib/suite-costs.json: target → positive seconds. */
export function parseCosts(json: unknown, source: string): Record<string, number> {
  const entries = typeof json === 'object' && json !== null ? Object.entries(json) : [];
  if (entries.length === 0 || Array.isArray(json)) {
    throw new SuiteShardError(
      `${source}: expected an object of target -> seconds. Fix: scripts/suite-costs.ts`,
    );
  }
  for (const [target, cost] of entries) {
    if (typeof cost !== 'number' || !(cost > 0)) {
      throw new SuiteShardError(
        `${source}: '${target}' costs ${JSON.stringify(cost)}; every cost is positive seconds. ` +
          'Fix: regenerate it with scripts/suite-costs.ts',
      );
    }
  }
  return Object.fromEntries(entries) as Record<string, number>;
}

export interface Suite {
  name: string;
  /** Of its tests, summed. */
  seconds: number;
  /** The compiled objects its binary is made from. */
  objects: ReadonlySet<string>;
}

interface Load {
  names: string[];
  seconds: number;
  objects: Set<string>;
}

/** The suites dealt so that no shard costs more than `most`; undefined when they do not fit. */
function fill(
  order: readonly Suite[],
  total: number,
  rest: ReadonlySet<string>,
  most: number,
): string[][] | undefined {
  let left = order;
  const shards: string[][] = [];
  for (let i = 0; i < total; i++) {
    const load: Load = { names: [], seconds: 0, objects: new Set(i === 0 ? rest : []) };
    const next: Suite[] = [];
    for (const suite of left) {
      let objects = load.objects.size;
      for (const object of suite.objects) if (!load.objects.has(object)) objects++;
      if (load.seconds + suite.seconds + objects * OBJECT_SECONDS > most) {
        next.push(suite);
        continue;
      }
      load.names.push(suite.name);
      load.seconds += suite.seconds;
      for (const object of suite.objects) load.objects.add(object);
    }
    left = next;
    shards.push(load.names.sort());
  }
  return left.length === 0 ? shards : undefined;
}

/**
 * `suites` split into `total` shards, the costliest as cheap as a simple search finds: the least
 * `most`, tried upwards from an even share or the costliest suite, at which filling one shard
 * after the other places every suite. Upwards, not by halves: with more room a shard takes
 * suites that share less, so a split can fit at one limit and not at a higher one. Those made
 * from the most objects go first, so the suites that need the whole engine end up together.
 * `rest` is what shard 1 compiles whatever it owns. Every suite lands in exactly one shard
 * whatever the costs say: they only BALANCE. A shard can be empty when one suite outweighs the
 * others.
 */
export function partition(
  suites: readonly Suite[],
  total: number,
  rest: ReadonlySet<string> = new Set(),
): string[][] {
  if (total > suites.length) {
    throw new SuiteShardError(
      `${total} shards of ${suites.length} suite(s): some would run nothing. Fix: ask for fewer`,
    );
  }
  const order = [...suites].sort(
    (a, b) =>
      b.objects.size - a.objects.size || b.seconds - a.seconds || (a.name < b.name ? -1 : 1),
  );
  const objects = new Set([...rest, ...order.flatMap((suite) => [...suite.objects])]);
  const all = order.reduce((sum, suite) => sum + suite.seconds, 0) + objects.size * OBJECT_SECONDS;
  const costliest = order.map(({ seconds, objects: { size } }) => seconds + size * OBJECT_SECONDS);
  const least = Math.max(all / total, ...costliest);
  // Ends by itself: at `all` the first shard takes every suite.
  for (let most = least; ; most += least / 100) {
    const shards = fill(order, total, rest, most);
    if (shards !== undefined) return shards;
  }
}

export interface Selection {
  /** What to build, by name; undefined: everything, as the gate does. */
  build?: string[];
  /** The suites this shard must find at least one test of, after its build. */
  owns: string[];
  /** ctest arguments that select this shard's tests. */
  ctest: string[];
}

/**
 * Every ctest name is `<target>.<gtest name>` (TEST_PREFIX in tests/CMakeLists.txt), and
 * `<target>_NOT_BUILT` stands for the tests of a binary that is not there.
 */
const testsOf = (targets: readonly string[]) => `^(${targets.join('|')})(\\.|_NOT_BUILT$)`;

/**
 * What `shard` builds and runs, given the partition every shard computes. `outputs` is the
 * whole build (defaultOutputs), and `later` the suites this run leaves to another.
 */
export function selection(
  groups: readonly string[][],
  shard: Shard,
  outputs: readonly string[] = [],
  later: readonly string[] = [],
): Selection {
  if (groups.length !== shard.total || shard.index > shard.total) {
    throw new SuiteShardError(
      `shard ${shard.index}/${shard.total} against a plan of ${groups.length} shard(s)`,
    );
  }
  const owns = groups[shard.index - 1] as string[];
  if (shard.index > 1) return { build: owns, owns, ctest: ['-R', testsOf(owns)] };
  const others = [...groups.slice(1).flat(), ...later];
  if (others.length === 0) return { owns, ctest: [] };
  const build = outputs.filter((output) => !others.includes(targetOf(output)));
  return { build, owns, ctest: ['-E', testsOf(others)] };
}

const gateArgv = (id: string) => {
  const found = GATE_STEPS.find((step) => step.id === id);
  if (!found) throw new SuiteShardError(`scripts/lib/gate.ts has no step '${id}'`);
  return found.argv;
};

/** The trees a suite is split in, and the gate steps that build and test each. */
export const SHARDED_TREES = {
  dev: { build: 'build', test: 'test' },
  asan: { build: 'asan-build', test: 'asan-test' },
} as const;
export type ShardedTree = keyof typeof SHARDED_TREES;

/**
 * The shard's two commands: the local gate's own for `tree`, with the shard's targets and
 * filter appended. Shard 1/1 is the gate, exactly.
 */
export function shardArgv(
  tree: ShardedTree,
  chosen: Selection,
): { build: string[]; test: string[] } {
  const steps = SHARDED_TREES[tree];
  const targets = chosen.build === undefined ? [] : ['--target', ...chosen.build];
  return {
    build: [...gateArgv(steps.build), ...targets],
    test: [...gateArgv(steps.test), ...chosen.ctest],
  };
}

/** A test as `ctest --show-only=json-v1` lists it. */
export interface ListedTest {
  name: string;
  command?: string[];
  properties?: Array<{ name: string; value: unknown }>;
}

export const listedTests = (json: string): ListedTest[] =>
  (JSON.parse(json) as { tests: ListedTest[] }).tests;

/**
 * What is wrong with the tests ctest lists for a shard after its build, as messages; none when
 * every suite it owns registered a test. A suite that built nothing lists as
 * `<target>_NOT_BUILT`, and one that discovered no test lists nothing at all: both are a shard
 * that would go green over tests it never ran. Only a test GoogleTest discovered counts, by the
 * filter it runs with: a bare `add_test` may carry the suite's name (`engine_cli_smoke.version`).
 * And only one that is enabled: ctest lists a DISABLED test and does not run it.
 */
export function listingProblems(listed: readonly ListedTest[], owns: readonly string[]): string[] {
  const problems = listed
    .filter(({ name }) => name.endsWith('_NOT_BUILT'))
    .map(({ name }) => `${name}: the binary was not built, so none of its tests are registered`);
  const discovered = listed.filter(
    ({ command, properties }) =>
      command?.some((word) => word.startsWith('--gtest_filter=')) &&
      !properties?.some(({ name, value }) => name === 'DISABLED' && value === true),
  );
  const seen = new Set(discovered.map(({ name }) => name.split('.')[0]));
  for (const target of owns) {
    if (!seen.has(target))
      problems.push(`${target}: ctest lists no test of this suite that is enabled`);
  }
  return problems;
}

/**
 * target → seconds, from the logs of one lane in one or more runs (every shard of
 * each): a test's cost is its mean across the runs, a suite's the sum of its tests.
 */
export function parseCtestLog(log: string): Record<string, number> {
  const tests = new Map<string, number[]>();
  for (const [, name = '', secs] of log.matchAll(
    /Test\s+#\d+: (\S+)(?: {2}# GetParam\(\) = .*?)? \.*\s*(?:Passed|\*\*\*\w+)\s+([\d.]+) sec/g,
  )) {
    tests.set(name, [...(tests.get(name) ?? []), Number(secs)]);
  }
  const costs: Record<string, number> = {};
  for (const [name, times] of tests) {
    const target = name.split('.')[0] as string;
    const mean = times.reduce((sum, t) => sum + t, 0) / times.length;
    costs[target] = (costs[target] ?? 0) + mean;
  }
  // A suite of instant tests still links and starts: never a zero, which reads as "free".
  return Object.fromEntries(
    Object.entries(costs).map(([target, cost]) => [target, Math.max(0.1, Number(cost.toFixed(1)))]),
  );
}

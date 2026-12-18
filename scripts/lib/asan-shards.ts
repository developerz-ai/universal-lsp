/**
 * How CI splits the ASan + UBSan suite across jobs: by TEST BINARY, not by test.
 *
 * WHY: with a warm ccache an ASan job's build is all link time — 240 sanitized
 * executables — and every `ctest -I` shard paid for
 * all of it to run a slice of the tests. A shard that owns whole binaries links
 * only those, so both the link and the tests divide by the shard count.
 *
 * Shard 1 is the whole-tree shard: it builds everything (`cmake --build --preset
 * asan`, as the local gate does — benches and fuzz targets included) and runs
 * every test NO OTHER shard claims, by exclusion. A test this file does not
 * understand (a bare add_test, a suite added a minute ago, a target missing from
 * the costs) therefore still runs, there: the shards cover the suite by
 * construction, not by a list somebody keeps.
 *
 * Pure: the plan is a function of the configured tree's target names, the
 * costs and the shard count, so every shard of one commit computes the same one.
 */
import { GATE_STEPS } from './gate.ts';

export class AsanShardError extends Error {}

export interface Shard {
  /** 1-based. */
  index: number;
  total: number;
}

/**
 * What shard 1 pays that the others do not, in the costs' unit (seconds of test time summed
 * over a suite, ~4 of which pass per wall second on a 4-core runner): linking the executables
 * it does not run, and the bare add_test tests. 80 s of wall time with full debug info in
 * every link (run 49279038442); a link without it takes a third of the CPU time.
 */
export const WHOLE_TREE_HANDICAP = 120;

/** A suite the costs do not name yet: about twice the median of those they do (1.4 s). */
export const UNMEASURED_COST = 3;

/** `2/6` → { index: 2, total: 6 }. */
export function parseShard(text: string): Shard {
  const m = /^([1-9]\d*)\/([1-9]\d*)$/.exec(text);
  const shard = { index: Number(m?.[1]), total: Number(m?.[2]) };
  if (!m || shard.index > shard.total) {
    throw new AsanShardError(`shard '${text}': expected <index>/<total>, 1-based, e.g. 2/6`);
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
        throw new AsanShardError(
          `test target '${target}' is not letters, digits and underscores. Fix: rename it, or ` +
            'escape target names in scripts/lib/asan-shards.ts',
        );
      }
      targets.add(target);
    }
  }
  return [...targets].sort();
}

/** `costs` as read from scripts/lib/asan-costs.json: target → positive seconds. */
export function parseCosts(json: unknown, source: string): Record<string, number> {
  const entries = typeof json === 'object' && json !== null ? Object.entries(json) : [];
  if (entries.length === 0 || Array.isArray(json)) {
    throw new AsanShardError(
      `${source}: expected an object of target -> seconds. Fix: scripts/asan-costs.ts`,
    );
  }
  for (const [target, cost] of entries) {
    if (typeof cost !== 'number' || !(cost > 0)) {
      throw new AsanShardError(
        `${source}: '${target}' costs ${JSON.stringify(cost)}; every cost is positive seconds. ` +
          'Fix: regenerate it with scripts/asan-costs.ts',
      );
    }
  }
  return Object.fromEntries(entries) as Record<string, number>;
}

/**
 * `targets` split into `total` groups of near-equal cost: the costliest suite
 * first, each to the lightest group so far (ties: the lower shard). Group 0 is
 * shard 1 and starts WHOLE_TREE_HANDICAP ahead. Every target lands in exactly
 * one group whatever the costs say — they only BALANCE the shards.
 */
export function partition(
  targets: readonly string[],
  costs: Readonly<Record<string, number>>,
  total: number,
): string[][] {
  const groups: string[][] = Array.from({ length: total }, () => []);
  const load = groups.map((_, i) => (i === 0 ? WHOLE_TREE_HANDICAP : 0));
  const cost = (target: string) => costs[target] ?? UNMEASURED_COST;
  const byCost = [...new Set(targets)].sort((a, b) => cost(b) - cost(a) || a.localeCompare(b));
  for (const target of byCost) {
    const lightest = load.indexOf(Math.min(...load));
    (groups[lightest] as string[]).push(target);
    load[lightest] = (load[lightest] as number) + cost(target);
  }
  return groups.map((group) => group.sort());
}

export interface Selection {
  /** Targets to build; empty means everything. */
  build: string[];
  /** The suites this shard must find at least one test of, after its build. */
  owns: string[];
  /** ctest arguments that select this shard's tests. */
  ctest: string[];
}

/** Every ctest name is `<target>.<gtest name>` (TEST_PREFIX in tests/CMakeLists.txt). */
const prefixed = (targets: readonly string[]) => `^(${targets.join('|')})\\.`;

/** What `shard` builds and runs, given the partition every shard computes. */
export function selection(groups: readonly string[][], shard: Shard): Selection {
  if (groups.length !== shard.total || shard.index > shard.total) {
    throw new AsanShardError(
      `shard ${shard.index}/${shard.total} against a plan of ${groups.length} shard(s)`,
    );
  }
  const owns = groups[shard.index - 1] as string[];
  if (shard.index > 1) return { build: owns, owns, ctest: ['-R', prefixed(owns)] };
  const others = groups.slice(1).flat();
  return { build: [], owns, ctest: others.length > 0 ? ['-E', prefixed(others)] : [] };
}

const gateArgv = (id: string) => {
  const found = GATE_STEPS.find((step) => step.id === id);
  if (!found) throw new AsanShardError(`scripts/lib/gate.ts has no step '${id}'`);
  return found.argv;
};

/**
 * The shard's two commands: the local gate's own `asan-build` and `asan-test`
 * with the shard's targets and filter appended. Shard 1/1 is the gate, exactly.
 */
export function shardArgv(chosen: Selection): { build: string[]; test: string[] } {
  const targets = chosen.build.length > 0 ? ['--target', ...chosen.build] : [];
  return {
    build: [...gateArgv('asan-build'), ...targets],
    test: [...gateArgv('asan-test'), ...chosen.ctest],
  };
}

/**
 * What is wrong with the tests `ctest -N` lists for a shard after its build, as
 * messages; none when every suite it owns registered a test. A suite that built
 * nothing lists as `<target>_NOT_BUILT`, and one that discovered no test lists
 * nothing at all: both are a shard that would go green over tests it never ran.
 */
export function listingProblems(listed: readonly string[], owns: readonly string[]): string[] {
  const problems = listed
    .filter((name) => name.endsWith('_NOT_BUILT'))
    .map((name) => `${name}: the binary was not built, so none of its tests are registered`);
  const seen = new Set(listed.map((name) => name.split('.')[0]));
  for (const target of owns) {
    if (!seen.has(target)) problems.push(`${target}: ctest lists no test of this suite`);
  }
  return problems;
}

/** The test names in `ctest -N` output. */
export const listedTests = (output: string) =>
  [...output.matchAll(/^\s*Test\s+#\d+: (\S+)/gm)].map((m) => m[1] ?? '');

/**
 * target → seconds, from the logs of one or more full ASan runs (every shard of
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

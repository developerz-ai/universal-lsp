#!/usr/bin/env bun
/**
 * What the Micro gate (micro.yml) is likely to say about this change, before a push.
 *
 *   bun run scripts/perf/micro-estimate.ts      against $BASE_REF (default origin/main)
 *
 * The gate's pins hold for one compiler, the runner's, and another's counts cannot be compared
 * with them. So the affected kernels are measured twice here, at the merge base and as they
 * are now, with this machine's compiler, and each pin is moved by the same ratio. AN ESTIMATE:
 * two compilers do not answer a change alike, so a count close to its tolerance can fall on
 * the other side in CI, which decides.
 *
 * A change that reaches no kernel builds nothing. The base is measured once per commit and
 * compiler (tmp/micro).
 */
import { existsSync, mkdirSync, rmSync } from 'node:fs';

import { cli } from '../lib/cli.ts';
import { run, runOrThrow } from '../lib/cmd.ts';
import { changedFiles, REPO_ROOT } from '../lib/git.ts';
import { fail, ok, step } from '../lib/log.ts';
import { lockTree } from '../lib/tree-lock.ts';
import { type Baseline, PerfGateError, parseBaseline } from './gate.ts';
import { affectedKernels, KERNEL_SOURCES } from './micro.ts';

const PINS = 'bench/baselines/micro.json';
const BENCH = 'build/perf/tests/engine/perf/engine_micro_bench';

type Counts = Record<string, number>;

/** What CI would likely refuse, one line per metric; none when every count stays in bounds. */
export function likelyRefused(
  base: Counts,
  now: Counts,
  pinsAtBase: Baseline['metrics'],
  pins: Baseline['metrics'],
): string[] {
  return Object.entries(now).flatMap(([metric, count]) => {
    const pin = pins[metric];
    if (pin === undefined) return [`${metric}: no pin in ${PINS}`];
    const before = base[metric];
    const pinned = pinsAtBase[metric]?.value;
    // New at this commit: nothing here says what the runner's compiler would count.
    if (before === undefined || pinned === undefined) return [];
    const expected = before === 0 ? count : (pinned * count) / before;
    const drift = pin.value === 0 ? (expected === 0 ? 0 : 1) : expected / pin.value - 1;
    if (Math.abs(drift) <= pin.tolerance) return [];
    const percent = (x: number) => `${(x * 100).toFixed(1)}%`;
    return [
      `${metric}: ${before} at the base, ${count} now; ${percent(drift)} from its pin, ` +
        `${percent(pin.tolerance)} allowed`,
    ];
  });
}

async function measure(bench: string, kernelsFrom: string): Promise<Counts> {
  // --record prints what was measured; no file there, so no other compiler's pin joins it.
  const argv = ['bun', 'run', 'scripts/perf/micro.ts', '--bench', bench, '--record'];
  const done = await run(
    [...argv, '--baseline', 'tmp/micro/none.json', '--changed-from', kernelsFrom],
    REPO_ROOT,
  );
  if (done.code !== 0) throw new PerfGateError(`${bench}: ${done.stderr}${done.stdout}`);
  const { metrics } = JSON.parse(done.stdout) as Baseline;
  return Object.fromEntries(Object.entries(metrics).map(([name, { value }]) => [name, value]));
}

async function build(root: string): Promise<string> {
  await runOrThrow(['cmake', '--preset', 'perf'], root);
  await runOrThrow(
    ['cmake', '--build', '--preset', 'perf', '--target', 'engine_micro_bench'],
    root,
  );
  return `${root}/${BENCH}`;
}

const output = async (argv: string[]) => {
  const done = await run(argv, REPO_ROOT);
  if (done.code !== 0) throw new PerfGateError(`${argv.join(' ')}: ${done.stderr.trim()}`);
  return done.stdout;
};

/** The kernels at `commit`, built from its own files beside this checkout's. */
async function measureBase(commit: string): Promise<Counts> {
  const compiler = Bun.hash(await output(['c++', '--version'])).toString(16);
  const known = `${REPO_ROOT}/tmp/micro/${commit}-${compiler}.json`;
  const tree = `${REPO_ROOT}/tmp/micro/base`;
  const all: Counts = existsSync(known) ? await Bun.file(known).json() : {};
  const wanted = affectedKernels(await changedFiles(commit), Object.keys(KERNEL_SOURCES));
  if (wanted.every((kernel) => `${kernel}.instructions` in all)) return all;
  step(`measuring the merge base ${commit.slice(0, 9)}`);
  rmSync(tree, { recursive: true, force: true });
  mkdirSync(tree, { recursive: true });
  try {
    await output(['sh', '-c', 'git archive "$1" | tar -x -C "$2"', 'sh', commit, tree]);
    const counts = { ...all, ...(await measure(await build(tree), commit)) };
    await Bun.write(known, JSON.stringify(counts));
    return counts;
  } finally {
    rmSync(tree, { recursive: true, force: true });
  }
}

async function main(): Promise<number> {
  cli({
    usage: 'bun run scripts/perf/micro-estimate.ts',
    about: 'Estimate the Micro gate on what this change reaches, against $BASE_REF.',
  });
  const ref = process.env.BASE_REF || 'origin/main';
  const commit = (await output(['git', 'merge-base', ref, 'HEAD'])).trim();
  const reached = affectedKernels(await changedFiles(commit), Object.keys(KERNEL_SOURCES));
  if (reached.length === 0) {
    ok('the change reaches no micro kernel: nothing to measure');
    return 0;
  }
  step(`micro kernels this change can move: ${reached.join(', ')}`);
  using _held = await lockTree('perf', 'micro-estimate.ts');
  const now = await measure(await build(REPO_ROOT), commit);
  const base = await measureBase(commit);
  const refused = likelyRefused(
    base,
    now,
    parseBaseline(JSON.parse(await output(['git', 'show', `${commit}:${PINS}`])), PINS).metrics,
    parseBaseline(await Bun.file(`${REPO_ROOT}/${PINS}`).json(), PINS).metrics,
  );
  if (refused.length === 0) {
    ok('the Micro gate would likely pass (an estimate: CI pins another compiler)');
    return 0;
  }
  fail(
    `the Micro gate would likely refuse this change:\n   ${refused.join('\n   ')}\n` +
      'A regression: fix it. Meant: re-pin from the block a CI run prints, and say why in the PR.',
  );
  return 1;
}

if (import.meta.main) process.exit(await main());

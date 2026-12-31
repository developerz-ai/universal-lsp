#!/usr/bin/env bun
/**
 * What the Micro gate (micro.yml) is likely to say about this change, before a push.
 *
 *   bun run scripts/perf/micro-estimate.ts      against $BASE_REF (default origin/main)
 *
 * The gate's pins hold for one compiler, the runner's. On that toolchain the counts here are
 * the runner's, so they are compared with the pins directly, as micro.yml does, and a refusal
 * fails. Another compiler's counts cannot be compared with them: the affected kernels are
 * measured twice, at the merge base and as they are now, and each pin is moved by the same
 * ratio. That is ADVICE only, never a failure: two compilers do not answer a change alike, and
 * with no count of the runner's own at the base the ratio can refuse what CI accepts.
 * If the archived base cannot build the benchmark, report that the ratio is unavailable.
 * The candidate must still build and measure successfully, and CI still judges the pins.
 *
 * A change that reaches no kernel builds nothing. The base is measured once per commit and
 * compiler (tmp/micro).
 */
import { existsSync, mkdirSync, realpathSync } from 'node:fs';
import { isAbsolute, relative, sep } from 'node:path';

import { lockBuild } from '../lib/build-turn.ts';
import { cli } from '../lib/cli.ts';
import { attach, run } from '../lib/cmd.ts';
import { changedFiles, REPO_ROOT } from '../lib/git.ts';
import { fail, ok, step, warn } from '../lib/log.ts';
import { scratchDir } from '../lib/scratch.ts';
import { type Baseline, PerfGateError, parseBaseline } from './gate.ts';
import { affectedKernels, KERNEL_SOURCES, type Measured, verdicts } from './micro.ts';

const PINS = 'bench/baselines/micro.json';
const BENCH = 'build/perf/tests/engine/perf/engine_micro_bench';
const CONFIGURE = ['cmake', '--preset', 'perf'];
const BUILD = ['cmake', '--build', '--preset', 'perf', '--target', 'engine_micro_bench'];

export class MicroBuildError extends PerfGateError {
  constructor(
    root: string,
    readonly exitCode: number,
    command = BUILD,
  ) {
    super(`${command.join(' ')} in ${root} exited ${exitCode}`);
  }
}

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

type Pins = Baseline & { toolchain?: string };

/** What micro.yml's own comparison refuses, on its toolchain: every row that is not ok. */
export function refusedOnPins(now: Measured, pins: Pins): string[] {
  return verdicts(now, pins)
    .filter((row) => row.verdict !== 'ok')
    .map((row) => `${row.metric}: ${row.measured} against its pin ${row.baseline}, ${row.verdict}`);
}

/** Binding on the pins' toolchain; otherwise the ratio estimate, which never fails a run. */
export async function verdictOf(
  now: Measured,
  pins: Pins,
  ratio: () => Promise<string[]>,
): Promise<{ binding: boolean; refused: string[] } | { unavailable: string }> {
  if (now.toolchain === pins.toolchain) return { binding: true, refused: refusedOnPins(now, pins) };
  try {
    return { binding: false, refused: await ratio() };
  } catch (error) {
    if (!(error instanceof MicroBuildError)) throw error;
    return { unavailable: error.message };
  }
}

async function measure(bench: string, kernelsFrom: string): Promise<Measured> {
  // --record prints what was measured; no file there, so no other compiler's pin joins it.
  const argv = ['bun', 'run', 'scripts/perf/micro.ts', '--bench', bench, '--record'];
  const done = await run(
    [...argv, '--baseline', 'tmp/micro/none.json', '--changed-from', kernelsFrom],
    REPO_ROOT,
  );
  if (done.code !== 0) throw new PerfGateError(`${bench}: ${done.stderr}${done.stdout}`);
  const { metrics, toolchain } = JSON.parse(done.stdout) as Baseline & { toolchain: string };
  const counts = Object.entries(metrics).map(([name, { value }]) => [name, value]);
  return { toolchain, metrics: Object.fromEntries(counts) };
}

async function build(root: string): Promise<string> {
  const configured = await attach(CONFIGURE, root);
  if (configured !== 0) throw new MicroBuildError(root, configured, CONFIGURE);
  const code = await attach(BUILD, root);
  if (code !== 0) throw new MicroBuildError(root, code);
  return `${root}/${BENCH}`;
}

const output = async (argv: string[]) => {
  const done = await run(argv, REPO_ROOT);
  if (done.code !== 0) throw new PerfGateError(`${argv.join(' ')}: ${done.stderr.trim()}`);
  return done.stdout;
};

async function unpackBase(commit: string, tree: string): Promise<void> {
  await output(['sh', '-c', 'git archive "$1" | tar -x -C "$2"', 'sh', commit, tree]);
}

/** Keep archived test sources out of this checkout, even if killed during the build. */
export async function measureArchivedBase(
  commit: string,
  unpack = unpackBase,
  count = async (tree: string, base: string) => (await measure(await build(tree), base)).metrics,
): Promise<Counts> {
  using scratch = scratchDir('ulsp-micro-');
  const fromCheckout = relative(realpathSync(REPO_ROOT), realpathSync(scratch.dir));
  if (!isAbsolute(fromCheckout) && !fromCheckout.startsWith(`..${sep}`)) {
    throw new PerfGateError(`${scratch.dir} is inside the checkout; set TMPDIR outside it`);
  }
  await unpack(commit, scratch.dir);
  return await count(scratch.dir, commit);
}

/** The kernels at `commit`, with only their counts cached in this checkout. */
async function measureBase(commit: string): Promise<Counts> {
  const compiler = Bun.hash(await output(['c++', '--version'])).toString(16);
  const cache = `${REPO_ROOT}/tmp/micro`;
  const known = `${cache}/${commit}-${compiler}.json`;
  const all: Counts = existsSync(known) ? await Bun.file(known).json() : {};
  const wanted = affectedKernels(await changedFiles(commit), Object.keys(KERNEL_SOURCES));
  if (wanted.every((kernel) => `${kernel}.instructions` in all)) return all;
  step(`measuring the merge base ${commit.slice(0, 9)}`);
  const counts = { ...all, ...(await measureArchivedBase(commit)) };
  mkdirSync(cache, { recursive: true });
  await Bun.write(known, JSON.stringify(counts));
  return counts;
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
  using _held = await lockBuild('perf', 'micro-estimate.ts');
  const now = await measure(await build(REPO_ROOT), commit);
  const pins = parseBaseline(await Bun.file(`${REPO_ROOT}/${PINS}`).json(), PINS) as Pins;
  const verdict = await verdictOf(now, pins, async () =>
    likelyRefused(
      await measureBase(commit),
      now.metrics,
      parseBaseline(JSON.parse(await output(['git', 'show', `${commit}:${PINS}`])), PINS).metrics,
      pins.metrics,
    ),
  );
  if ('unavailable' in verdict) {
    warn(
      `Micro estimate unavailable: the merge base ${commit.slice(0, 9)} did not build. ` +
        `The candidate benchmark ran; no ratio was compared. CI judges the pinned counts.\n` +
        verdict.unavailable,
    );
    return 0;
  }
  const { binding, refused } = verdict;
  if (refused.length === 0) {
    ok(
      binding
        ? `the Micro gate passes on its own toolchain (${pins.toolchain})`
        : `the Micro gate would likely pass (an estimate: CI pins ${pins.toolchain}, this is ${now.toolchain})`,
    );
    return 0;
  }
  if (!binding) {
    warn(
      `the Micro gate might refuse this change; advice only, as ${now.toolchain} is not the ` +
        `pins' ${pins.toolchain}, and CI decides:\n   ${refused.join('\n   ')}`,
    );
    return 0;
  }
  fail(
    `the Micro gate refuses this change on its own toolchain:\n   ${refused.join('\n   ')}\n` +
      'A regression: fix it. Meant: re-pin from the block a CI run prints, and say why in the PR.',
  );
  return 1;
}

if (import.meta.main) {
  try {
    process.exit(await main());
  } catch (error) {
    if (!(error instanceof MicroBuildError)) throw error;
    fail(error.message);
    process.exit(error.exitCode);
  }
}

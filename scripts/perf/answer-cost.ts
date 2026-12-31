#!/usr/bin/env bun
/**
 * The answer-cost gate: the instructions of an `impact`, a `relations` and an `explore` on
 * ripgrep at its pinned commit (tests/corpus/manifest.json), under callgrind, compared with
 * bench/baselines/answers.json at ±10%, and those of indexing it at ±5%.
 *
 * The macro bench times these commands too, but hosted runners differ by up to 2.7 in speed, so a
 * time has room for 50%, and `ulsp impact` became 31% slower in 1.5 behind a green gate. A count is
 * the same on each of them. It has to be of real code: what grew was that one more file is parsed
 * to tell what a name means, and the projects that query-growth.ts makes have no such place.
 *
 *   bun run scripts/perf/answer-cost.ts [ulsp binary]      (default build/release/ulsp)
 *
 * One thread, for which one reads a file first is chance. And questions that end long before the
 * eight seconds an answer has: callgrind takes tens of times as long, and `explore Searcher`, cut
 * short there, counted from 90 to 320 million. No other limit cuts them short, and an answer that
 * is not the one at full speed fails (countAnswer).
 *
 * A count belongs to a compiler, which the binary names. On another than the pins' nothing is
 * compared, and that is said; in CI it fails, or a new runner image would end the gate without a
 * word. A count that moved either way fails, as in micro.ts: the block to pin is printed, and the
 * PR says why it moved.
 */
import { existsSync, mkdirSync } from 'node:fs';
import { resolve } from 'node:path';

import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok } from '../lib/log.ts';
import { planWorkers } from '../lib/mem-budget.ts';
import { runPool } from '../lib/pool.ts';
import { scratchDir } from '../lib/scratch.ts';
import { fetchOne, resolveTarget } from '../qa/corpus.ts';
import { loadManifest } from '../qa/corpus-manifest.ts';
import { corpusDir } from '../qa/lib/paths.ts';
import { QaError } from '../qa/lib/stats.ts';
import {
  type Baseline,
  compare,
  markdown,
  PerfGateError,
  parseBaseline,
  type Row,
} from './gate.ts';
import {
  collected,
  countAnswer,
  type Query,
  QueryGrowthError,
  SETTLED_MS,
  stillClock,
} from './query-growth.ts';

export const PROJECT = 'ripgrep';
export const PINS = 'bench/baselines/answers.json';
/** The counts of one binary are within 0.1% of each other. The rest is room for small changes. */
const TOLERANCE = 0.1;
/** Indexing the project: four counts of one binary were within 0.05%, by one thread and by four. */
export const INDEX = 'init';
const INDEX_TOLERANCE = 0.05;
const toleranceOf = (metric: string) => (metric === INDEX ? INDEX_TOLERANCE : TOLERANCE);

export const ANSWERS: Query[] = [
  {
    args: ['impact', 'Searcher'],
    answer: { field: 'dependents', key: 'name', value: 'HiArgs::searcher' },
  },
  {
    args: ['relations', 'GlobSet'],
    answer: { field: 'incoming', key: 'name', value: 'DecompressionMatcher::globs' },
  },
  {
    args: ['explore', 'DecompressionMatcher'],
    answer: { field: 'text', value: 'pub struct DecompressionMatcher {' },
  },
];

export type Pins = Baseline & { toolchain: string };

/** The compilers of a binary, from `readelf -p .comment`: `gcc 15.2.0`. */
export function toolchainOf(comment: string): string {
  const named = [
    ...[...comment.matchAll(/\bclang version (\d+\.\d+\.\d+)/g)].map((m) => `clang ${m[1]}`),
    ...[...comment.matchAll(/\bGCC: \(.*\) (\d+\.\d+\.\d+)/g)].map((m) => `gcc ${m[1]}`),
  ];
  if (named.length === 0) throw new PerfGateError(`the binary names no compiler:\n${comment}`);
  return [...new Set(named)].sort().join(', ');
}

/** What was measured against what is pinned. Neither has a row that passes without the other. */
export function judge(metrics: Record<string, number>, pins: Pins): Row[] {
  const unpinned = Object.entries(metrics).filter(([metric]) => !(metric in pins.metrics));
  return [
    ...compare({ corpus: pins.corpus, metrics }, pins),
    ...unpinned.map(
      ([metric, measured]): Row => ({
        metric,
        baseline: Number.NaN,
        measured,
        delta: null,
        tolerance: toleranceOf(metric),
        verdict: 'no baseline',
        better: 'lower',
      }),
    ),
  ];
}

/** The pins that `metrics` would be. */
export const repin = (toolchain: string, metrics: Record<string, number>, box: string): Pins => ({
  corpus: 'answers',
  box,
  toolchain,
  metrics: Object.fromEntries(
    Object.entries(metrics).map(([metric, value]) => [
      metric,
      { value, tolerance: toleranceOf(metric), better: 'lower' },
    ]),
  ),
});

/** The instructions of an index from nothing. What is in it says that there was work. */
async function countIndex(
  ulsp: string,
  root: string,
  env: Record<string, string | undefined>,
): Promise<number> {
  const init = [ulsp, 'init', '--no-marker', '--json'];
  const made = await run(
    ['valgrind', '--tool=callgrind', '--callgrind-out-file=/dev/null', ...init],
    root,
    env,
  );
  if (made.code !== 0)
    throw new QueryGrowthError(`ulsp init exited ${made.code} under callgrind: ${made.stderr}`);
  const files = JSON.parse(made.stdout).data?.index?.files;
  if (!(files > 0))
    throw new QueryGrowthError(`ulsp init indexed no file under callgrind: ${made.stdout}`);
  return collected(made.stderr);
}

async function measure(ulsp: string): Promise<Record<string, number>> {
  const project = (await loadManifest()).repos.find(({ name }) => name === PROJECT);
  if (!project) throw new QaError(`tests/corpus/manifest.json has no ${PROJECT}`);
  mkdirSync(corpusDir(), { recursive: true });
  await fetchOne(project, corpusDir(), false);
  const { root } = await resolveTarget(PROJECT);
  await Bun.sleep(SETTLED_MS); // what was unpacked just now would be read again by each question
  using scratch = scratchDir('ulsp-answer-cost-');
  // Its own cache and runtime directory: neither a stale index nor a running daemon answers.
  const env = {
    ...process.env,
    XDG_CACHE_HOME: `${scratch.dir}/cache`,
    XDG_RUNTIME_DIR: scratch.dir,
    ULSP_MAX_THREADS: '1',
  };
  const still = await stillClock(scratch.dir);
  const init = await run([ulsp, 'init', '--no-marker'], root, env);
  if (init.code !== 0) throw new QueryGrowthError(`ulsp init exited ${init.code}: ${init.stderr}`);
  const jobs: [string, () => Promise<number>][] = [
    [INDEX, () => countIndex(ulsp, root, { ...env, XDG_CACHE_HOME: `${scratch.dir}/anew` })],
    ...ANSWERS.map((query): [string, () => Promise<number>] => [
      query.args.join(' '),
      () => countAnswer(ulsp, query, root, env, still),
    ]),
  ];
  const counts = await runPool(jobs, planWorkers().aux, async ([metric, count]) => [
    metric,
    await count(),
  ]);
  return Object.fromEntries(counts);
}

async function main(): Promise<number> {
  const { args } = cli({
    usage: 'bun run scripts/perf/answer-cost.ts [ulsp binary]',
    about: 'Fail when an answer on a real project, or its index, costs other than is pinned.',
    args: [0, 1],
  });
  if (process.platform !== 'linux') {
    ok('answer cost: not measured here, valgrind runs on Linux; CI measures it on every change');
    return 0;
  }
  if (Bun.which('valgrind') === null) {
    fail('answer cost: valgrind is not installed. Fix: sudo apt install valgrind');
    return 1;
  }
  const ulsp = resolve(REPO_ROOT, args[0] ?? 'build/release/ulsp');
  const comment = await run(['readelf', '-p', '.comment', ulsp]);
  if (comment.code !== 0) throw new PerfGateError(`readelf ${ulsp}: ${comment.stderr}`);
  const toolchain = toolchainOf(comment.stdout);
  const file = `${REPO_ROOT}/${PINS}`;
  const pins = existsSync(file)
    ? (parseBaseline(await Bun.file(file).json(), PINS) as Pins)
    : undefined;
  const comparable = pins?.toolchain === toolchain;
  const pinnedFor = pins?.toolchain ?? 'no compiler yet';
  if (!comparable && process.env.GITHUB_ACTIONS !== 'true') {
    ok(`answer cost: not compared here, this is ${toolchain} and the pins are for ${pinnedFor}`);
    return 0;
  }

  const metrics = await measure(ulsp);
  const runId = process.env.GITHUB_RUN_ID;
  const box = runId ? `GitHub ubuntu-latest, release preset, run ${runId}` : 'not a runner';
  const block = JSON.stringify(repin(toolchain, metrics, box), null, 2);
  if (!comparable) {
    fail(
      `answer cost: this is ${toolchain} and the pins are for ${pinnedFor}: nothing was compared ` +
        `against ${PINS}. Replace that file with what this run measured:\n${block}`,
    );
    return 1;
  }
  const rows = judge(metrics, pins);
  console.log(markdown('answers', rows));
  const moved = rows.filter((row) => row.verdict !== 'ok').map((row) => row.metric);
  if (moved.length === 0) {
    ok(
      `answer cost: every answer within ${TOLERANCE * 100}% of its pin, the index within ${INDEX_TOLERANCE * 100}%`,
    );
    return 0;
  }
  fail(
    `answer cost: '${moved.join("', '")}' moved past the tolerance against ${PINS}. Dearer: find ` +
      `where with bin/dev profile ${moved[0]} --root <${PROJECT}>, and fix it. Cheaper, or worth ` +
      `it: replace that file with this block, and say why in the PR:\n${block}`,
  );
  return 1;
}

if (import.meta.main) {
  try {
    process.exit(await main());
  } catch (error) {
    const known = [PerfGateError, QaError, QueryGrowthError].some((kind) => error instanceof kind);
    if (!known) throw error;
    fail(`answer cost: ${(error as Error).message}`);
    process.exit(1);
  }
}

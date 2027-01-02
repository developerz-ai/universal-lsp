#!/usr/bin/env bun
/**
 * The micro gate (docs/engine/performance.md §Gates): instruction counts and
 * heap allocations of the engine's hot kernels (tests/engine/perf), compared
 * with bench/baselines/micro.json at ±3% (instructions) and ±2% (allocations); what
 * loading a language costs, at ±25%.
 *
 *   bun run scripts/perf/micro.ts --bench <engine_micro_bench> \
 *       [--baseline bench/baselines/micro.json] [--changed-from <ref>] [--record]
 *
 * Instruction counts come from callgrind, collected only under the kernel's
 * `micro_kernel_measured` frame: deterministic on a shared runner where wall
 * clock is not, which is what lets this gate a PR. They are a property of the
 * compiler as much as of the code, so the baseline names its toolchain and a
 * different one is refused, not compared. `--changed-from` runs only the
 * kernels the diff can move. A deterministic count that moved past its
 * tolerance either way fails: an improvement is re-pinned in the PR that made
 * it, or the next regression hides under the stale value.
 *
 * `--record` prints a baseline for what it measured: how a re-pin is made (on
 * the runner the gate runs on — its log carries the same block on failure).
 */
import { readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { run } from '../lib/cmd.ts';
import { changedFiles, REPO_ROOT, UNKNOWN_BASE } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import {
  type Baseline,
  compare,
  markdown,
  PerfGateError,
  parseBaseline,
  type Row,
} from './gate.ts';
import { unlistedCode } from './measured-code.ts';

/** `load_<plugin>`: what the first file of a language costs a process, one kernel a plugin. */
const LOAD = 'load_';
const LOAD_SOURCES = [
  'analysis/src/extract/rules_from_plugin.cpp',
  'analysis/src/extract/vocabulary.cpp',
  'analysis/include/analysis/extract/',
  'analysis/src/grammars/',
  'analysis/src/parse/',
  'analysis/include/analysis/parse/',
  'analysis/src/types/rule_index.cpp',
  'analysis/src/types/rules.cpp',
  'analysis/include/analysis/types/',
  'engine/src/core/hash.cpp',
  'engine/src/core/thread_time.cpp',
  'engine/src/plugin/',
  'engine/include/engine/plugin/',
];
const officialPlugins = readdirSync(join(REPO_ROOT, 'plugins'), { withFileTypes: true })
  .filter((entry) => entry.isDirectory())
  .map((entry) => entry.name);

/**
 * What each kernel's count depends on, beyond the global inputs below. A run that finds the kernel
 * in a file of neither is refused (measured-code.ts).
 */
export const KERNEL_SOURCES: Record<string, string[]> = {
  position: ['engine/src/text/', 'engine/include/engine/text/'],
  interner: ['engine/src/core/string_store.cpp', 'engine/include/engine/core/string_store.hpp'],
  search_build: [
    'analysis/src/search/',
    'analysis/include/analysis/search/',
    'analysis/src/index/',
    'analysis/include/analysis/index/',
    'analysis/include/analysis/extract/',
    'engine/src/core/hash.cpp',
  ],
  search_query: [
    'analysis/src/search/',
    'analysis/include/analysis/search/',
    'analysis/src/index/',
    'analysis/include/analysis/index/',
    'analysis/include/analysis/extract/',
    'analysis/src/extract/operator_names.cpp', // `operator[]` as somebody types it
    'analysis/src/rank/score.cpp',
    'analysis/include/analysis/rank/',
  ],
  // Inference runs the rules Python's plugin declares; the file is parsed before it is measured.
  types_python: [
    'analysis/src/types/',
    'analysis/include/analysis/types/',
    'analysis/include/analysis/parse/ts_handles.hpp',
    'analysis/src/parse/parent_cache.cpp',
    'analysis/src/parse/time_limit.cpp',
    // A type in quotes is parsed when a name in it is asked for.
    'analysis/src/parse/quoted_types.cpp',
    'analysis/src/parse/node_parts.cpp',
    'analysis/src/parse/unseen_macros.cpp',
    'engine/src/core/hash.cpp',
    'engine/src/core/thread_time.cpp', // the limit each parse has
    'plugins/python/',
  ],
  ...Object.fromEntries(
    officialPlugins.map((dir) => [LOAD + dir, [...LOAD_SOURCES, `plugins/${dir}/`]]),
  ),
};

/** A change here can move every kernel's count. micro.yml's path filter covers these (micro.test.ts). */
export const GLOBAL_SOURCES = [
  '.github/workflows/micro.yml',
  'tests/engine/perf/',
  'tests/engine/CMakeLists.txt',
  'tests/CMakeLists.txt',
  'scripts/perf/micro.ts',
  'scripts/perf/gate.ts',
  'bench/baselines/micro.json',
  'CMakePresets.json',
  'CMakeLists.txt',
  'cmake/',
  'third_party/',
  'engine/include/engine/core/',
];

export const TOLERANCE = { instructions: 0.03, allocs: 0.02, alloc_bytes: 0.02 } as const;
/**
 * Of every count of a `load_` kernel. One moves with each pattern a plugin gains, and what it is
 * there to catch is a query that costs many times what the others do.
 */
export const LOAD_TOLERANCE = 0.25;

/** The kernels a change to `changed` can move; every kernel when the base is unknown. */
export function affectedKernels(changed: string[], kernels: string[]): string[] {
  const touches = (prefixes: string[]) =>
    changed.some((f) => f === UNKNOWN_BASE || prefixes.some((p) => f.startsWith(p)));
  if (touches(GLOBAL_SOURCES)) return kernels;
  return kernels.filter((k) => {
    const sources = KERNEL_SOURCES[k];
    if (!sources) {
      throw new PerfGateError(
        `kernel "${k}" has no entry in KERNEL_SOURCES (scripts/perf/micro.ts): add the paths its count depends on`,
      );
    }
    return touches(sources);
  });
}

/** Instructions callgrind collected: the `totals:` line of its out file. */
export function callgrindTotal(out: string): number {
  const line = out.split('\n').find((l) => l.startsWith('totals:'));
  const n = line ? Number(line.slice('totals:'.length).trim().split(/\s+/)[0]) : Number.NaN;
  if (!Number.isFinite(n) || n <= 0) {
    throw new PerfGateError(
      'callgrind collected no instructions: the bench lost its micro_kernel_measured frame (inlined or renamed?)',
    );
  }
  return n;
}

export interface BenchLine {
  kernel: string;
  checksum: number;
  allocs: number;
  alloc_bytes: number;
  toolchain: string;
}

/** The bench's `json {...}` line. */
export function benchLine(stdout: string): BenchLine {
  const line = stdout.split('\n').find((l) => l.startsWith('json '));
  if (!line) throw new PerfGateError(`engine_micro_bench printed no json line:\n${stdout}`);
  return JSON.parse(line.slice(5)) as BenchLine;
}

export interface Measured {
  toolchain: string;
  metrics: Record<string, number>;
}

/**
 * Rows for the measured kernels only. A moved count fails either way, and so
 * does a measured count the baseline does not pin (a deleted pin is not a pass).
 */
export function verdicts(measured: Measured, baseline: Baseline & { toolchain?: string }): Row[] {
  if (baseline.toolchain !== measured.toolchain) {
    throw new PerfGateError(
      `bench/baselines/micro.json is pinned for "${baseline.toolchain}", this build is "${measured.toolchain}": ` +
        'instruction counts compare only within one toolchain. Run the gate where it runs in CI (micro.yml), ' +
        'or re-pin from its --record block in a PR that says why.',
    );
  }
  const kernels = new Set(Object.keys(measured.metrics).map((m) => m.split('.')[0]));
  const scoped: Baseline = {
    ...baseline,
    metrics: Object.fromEntries(
      Object.entries(baseline.metrics).filter(([m]) => kernels.has(m.split('.')[0] ?? '')),
    ),
  };
  const unpinned: Row[] = Object.keys(measured.metrics)
    .filter((m) => !(m in baseline.metrics))
    .map((metric) => ({
      metric,
      baseline: Number.NaN,
      measured: measured.metrics[metric] ?? null,
      delta: null,
      tolerance: 0,
      verdict: 'no baseline',
      better: 'lower',
    }));
  return [...compare({ corpus: baseline.corpus, metrics: measured.metrics }, scoped), ...unpinned];
}

export const microFailed = (rows: Row[]) => rows.some((r) => r.verdict !== 'ok');

/**
 * Kernels the baseline pins that the bench no longer lists: a removed or
 * renamed kernel must take its pins with it, or they silently stop gating.
 */
export function orphanedPins(baseline: Baseline, listed: string[]): string[] {
  const kernels = new Set(Object.keys(baseline.metrics).map((m) => m.split('.')[0] ?? ''));
  return [...kernels].filter((k) => !listed.includes(k)).sort();
}

/**
 * A baseline pinning `measured`, for --record: the measured counts over
 * `previous`'s pins, so a scoped run's block is still a whole baseline. A
 * toolchain change keeps nothing: counts never mix compilers.
 */
export function record(
  measured: Measured,
  box: string,
  previous?: Baseline & { toolchain?: string },
): Baseline & { toolchain: string } {
  const kept = previous?.toolchain === measured.toolchain ? previous.metrics : {};
  return {
    corpus: 'micro',
    box,
    toolchain: measured.toolchain,
    metrics: {
      ...kept,
      ...Object.fromEntries(
        Object.entries(measured.metrics).map(([name, value]) => {
          const kind = name.split('.')[1] as keyof typeof TOLERANCE;
          const tolerance = name.startsWith(LOAD) ? LOAD_TOLERANCE : TOLERANCE[kind];
          return [name, { value, tolerance, better: 'lower' as const }];
        }),
      ),
    },
  };
}

async function runKernel(bench: string, kernel: string, scratch: string) {
  if (Bun.which('valgrind') === null)
    throw new PerfGateError('valgrind is not installed. Fix: sudo apt install valgrind');
  const out = join(scratch, `${kernel}.callgrind`);
  const r = await run([
    'valgrind',
    '--tool=callgrind',
    `--callgrind-out-file=${out}`,
    '--toggle-collect=*micro_kernel_measured*',
    bench,
    kernel,
  ]);
  if (r.code !== 0) throw new PerfGateError(`${bench} ${kernel} exited ${r.code}:\n${r.stderr}`);
  const line = benchLine(r.stdout);
  const profile = readFileSync(out, 'utf8');
  const sources = [...(KERNEL_SOURCES[kernel] ?? []), ...GLOBAL_SOURCES];
  const unlisted = unlistedCode(profile, sources, REPO_ROOT);
  if (unlisted.length > 0) {
    throw new PerfGateError(
      `kernel "${kernel}" runs code that KERNEL_SOURCES (scripts/perf/micro.ts) does not list, so a ` +
        `change there would not measure it. Add the file that defines each:\n  ${unlisted.join('\n  ')}`,
    );
  }
  return { line, instructions: callgrindTotal(profile) };
}

async function main(argv: string[]): Promise<number> {
  const value = (flag: string) => {
    const at = argv.indexOf(flag);
    return at < 0 ? undefined : argv[at + 1];
  };
  const bench = value('--bench');
  const baselineFile = value('--baseline') ?? 'bench/baselines/micro.json';
  const changedFrom = value('--changed-from');
  if (!bench) {
    console.error(
      'usage: scripts/perf/micro.ts --bench <engine_micro_bench> [--baseline <file>] [--changed-from <ref>] [--record]',
    );
    return 2;
  }
  const listed = await run([bench, '--list']);
  if (listed.code !== 0) throw new PerfGateError(`${bench} --list failed: ${listed.stderr}`);
  const all = listed.stdout
    .split('\n')
    .filter(Boolean)
    .map((l) => l.split('\t')[0] ?? '');
  if (!argv.includes('--record') && (await Bun.file(baselineFile).exists())) {
    const orphans = orphanedPins(
      parseBaseline(await Bun.file(baselineFile).json(), baselineFile),
      all,
    );
    if (orphans.length > 0) {
      console.error(
        `micro gate: ${baselineFile} pins kernels the bench no longer lists: ${orphans.join(', ')}. ` +
          'Remove their pins in the PR that removed or renamed them.',
      );
      return 1;
    }
  }
  const kernels = changedFrom ? affectedKernels(await changedFiles(changedFrom), all) : all;
  if (kernels.length === 0) {
    console.log('micro gate: the change reaches no kernel; nothing to measure');
    return 0;
  }
  using scratch = scratchDir('ulsp-micro-');
  const measured: Measured = { toolchain: '', metrics: {} };
  for (const kernel of kernels) {
    const { line, instructions } = await runKernel(bench, kernel, scratch.dir);
    measured.toolchain = line.toolchain;
    measured.metrics[`${kernel}.instructions`] = instructions;
    measured.metrics[`${kernel}.allocs`] = line.allocs;
    measured.metrics[`${kernel}.alloc_bytes`] = line.alloc_bytes;
  }
  // --record may start a baseline from nothing; a comparison needs one.
  const recording = argv.includes('--record');
  const baseline =
    recording && !(await Bun.file(baselineFile).exists())
      ? undefined
      : parseBaseline(await Bun.file(baselineFile).json(), baselineFile);
  const pinned = JSON.stringify(
    record(measured, process.env.MICRO_BOX ?? 'local', baseline),
    null,
    2,
  );
  if (recording || baseline === undefined) {
    console.log(pinned);
    return 0;
  }
  let rows: Row[];
  try {
    rows = verdicts(measured, baseline);
  } catch (e) {
    console.error(`${(e as Error).message}\n\nmeasured here (--record):\n${pinned}`);
    return 1;
  }
  const table = markdown('micro', rows);
  console.log(table);
  if (process.env.GITHUB_STEP_SUMMARY) {
    const before = await Bun.file(process.env.GITHUB_STEP_SUMMARY)
      .text()
      .catch(() => '');
    await Bun.write(process.env.GITHUB_STEP_SUMMARY, `${before}${table}\n\n`);
  }
  if (rows.some((row) => row.verdict === 'no baseline')) {
    const names = new Set(
      rows.filter((r) => r.verdict === 'no baseline').map((r) => r.metric.split('.')[0]),
    );
    console.error(
      `micro gate: no baseline for ${[...names].join(', ')}, so nothing was compared and this is ` +
        `not a pass. Pin what was measured here: make this block ${baselineFile}.\n${pinned}`,
    );
    return 1;
  }
  if (microFailed(rows)) {
    console.error(
      `micro gate: a deterministic count moved past its tolerance against ${baselineFile}. ` +
        `A regression: fix it. An improvement: re-pin in this PR (the block below, measured here).\n${pinned}`,
    );
    return 1;
  }
  return 0;
}

if (import.meta.main) process.exit(await main(process.argv.slice(2)));

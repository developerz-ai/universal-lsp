#!/usr/bin/env bun
/**
 * `bin/qa <command>` — dev-time QA against real repositories (plan 101 slice 22).
 * Never part of `bin/check` or the PR gate: it needs the network (corpus), docker,
 * codegraph or a model CLI, and its numbers are runner-noisy. The nightly workflow
 * runs the subset that needs none of those extras.
 */
import { readFileSync } from 'node:fs';

import { fail } from '../lib/log.ts';
import { QaError } from './lib/stats.ts';

/**
 * One expected definition or reference from an offline SCIP index. SCIP files are
 * test data only (plan 101/10): the harness never produces them and never runs an
 * indexer. A reference is correct when ulsp's definition candidate set contains its
 * symbol; precision/recall are computed over those candidate sets.
 */
export interface ScipCase {
  file: string;
  line: number;
  name: string;
  kind: 'definition' | 'reference';
  symbol: string;
  language?: string;
}

export interface ScipFixture {
  corpus: string;
  revision: string;
  cases: ScipCase[];
}

export interface ScipComparison {
  corpus: string;
  revision: string;
  precision: number;
  recall: number;
  truePositives: number;
  falsePositives: number;
  falseNegatives: number;
  total: number;
}

/** Pointwise precision/recall: nth expected case vs nth candidate set. */
export function compareScip(fixture: ScipFixture, candidates: string[][]): ScipComparison {
  const expected = fixture.cases.map((c) => c.symbol);
  if (expected.length !== candidates.length)
    throw new QaError(
      `${fixture.corpus}: ${candidates.length} ulsp candidate sets for ${expected.length} SCIP cases`,
    );
  let tp = 0;
  let fp = 0;
  let fn = 0;
  for (let i = 0; i < expected.length; i++) {
    const want = expected[i] as string;
    const got = new Set(candidates[i] ?? []);
    if (got.has(want)) tp++;
    else fn++;
    for (const symbol of got) if (symbol !== want) fp++;
  }
  const precision = tp + fp === 0 ? 1 : tp / (tp + fp);
  const recall = tp + fn === 0 ? 1 : tp / (tp + fn);
  return {
    corpus: fixture.corpus,
    revision: fixture.revision,
    precision,
    recall,
    truePositives: tp,
    falsePositives: fp,
    falseNegatives: fn,
    total: expected.length,
  };
}

export function validateScipBaseline(
  baseline: unknown,
  result: Pick<ScipComparison, 'corpus' | 'revision'>,
  path: string,
): asserts baseline is ScipComparison {
  if (typeof baseline !== 'object' || baseline === null)
    throw new QaError(`${path}: expected a baseline object`);
  if (!('corpus' in baseline) || baseline.corpus !== result.corpus)
    throw new QaError(`${path}: baseline corpus does not match ${result.corpus}`);
  if (
    !('revision' in baseline) ||
    baseline.revision !== result.revision ||
    baseline.revision === 'unmeasured'
  )
    throw new QaError(
      `${path}: baseline revision does not match measured revision ${result.revision}`,
    );
  for (const key of ['precision', 'recall'] as const) {
    if (
      !(key in baseline) ||
      typeof baseline[key] !== 'number' ||
      !Number.isFinite(baseline[key]) ||
      baseline[key] < 0 ||
      baseline[key] > 1
    )
      throw new QaError(`${path}: baseline requires finite ${key} in [0, 1]`);
  }
}

/**
 * `bin/qa scip <corpus>` compares ulsp candidate sets from a JSON file against an
 * offline SCIP fixture. Both inputs are data; no indexer, network or model is run.
 * `--candidates <file>` supplies `string[][]`; `--baseline <file>` pins the expected
 * numbers. Without a baseline the comparison is reported, not gated.
 */
function scipMain(args: string[]): number {
  if (args.length === 0 || args[0] === 'help' || args[0] === '--help') {
    console.log(
      'usage: bin/qa scip <corpus> --fixture <file> --candidates <file> [--baseline <file>]',
    );
    return 0;
  }
  const corpus = args[0] as string;
  const fixturePath = readFlag(args, '--fixture');
  const candidatesPath = readFlag(args, '--candidates');
  const baselinePath = readFlagOptional(args, '--baseline');
  const fixture = readJson<ScipFixture>(fixturePath, 'SCIP fixture');
  if (fixture.corpus !== corpus)
    throw new QaError(
      `fixture corpus "${fixture.corpus}" does not match requested corpus "${corpus}"`,
    );
  if (!Array.isArray(fixture.cases) || fixture.cases.length === 0)
    throw new QaError(`${fixturePath}: fixture has no cases`);
  const candidates = readJson<string[][]>(candidatesPath, 'ulsp candidates');
  if (!Array.isArray(candidates)) throw new QaError(`${candidatesPath}: expected an array`);
  const result = compareScip(fixture, candidates);
  console.log(
    `${result.corpus}@${result.revision}: precision ${result.precision.toFixed(4)} ` +
      `recall ${result.recall.toFixed(4)} (tp ${result.truePositives}, ` +
      `fp ${result.falsePositives}, fn ${result.falseNegatives}, n ${result.total})`,
  );
  if (baselinePath === undefined) return 0;
  const baseline = readJson<unknown>(baselinePath, 'SCIP baseline');
  validateScipBaseline(baseline, result, baselinePath);
  const drift =
    Math.abs(baseline.precision - result.precision) > 0.01 ||
    Math.abs(baseline.recall - result.recall) > 0.01;
  if (drift) {
    console.error(
      `SCIP regression against ${baselinePath}: baseline precision ${baseline.precision.toFixed(4)} ` +
        `recall ${baseline.recall.toFixed(4)} (tolerance 0.01)`,
    );
    return 1;
  }
  return 0;
}

function readFlag(args: string[], flag: string): string {
  const value = readFlagOptional(args, flag);
  if (value === undefined) throw new QaError(`${flag} is required`);
  return value;
}

function readFlagOptional(args: string[], flag: string): string | undefined {
  const at = args.indexOf(flag);
  if (at === -1) return undefined;
  const value = args[at + 1];
  if (value === undefined) throw new QaError(`${flag} needs a value`);
  return value;
}

function readJson<T>(path: string, what: string): T {
  let text: string;
  try {
    text = readFileSync(path, 'utf8');
  } catch (e) {
    throw new QaError(`cannot read ${what} ${path}: ${String(e)}`);
  }
  try {
    return JSON.parse(text) as T;
  } catch (e) {
    throw new QaError(`invalid ${what} ${path}: ${String(e)}`);
  }
}

export const COMMANDS: Array<[string, string]> = [
  [
    'corpus [list | fetch [--pin] [name...]]',
    'the pinned corpus: list it, fetch + verify tarballs',
  ],
  ['smoke [repo...]', 'init / status / sync / edit-sync / query mix per repo; table + JSON'],
  ['mcp [repo]', 'scripted MCP stdio session: shapes, bad args, cancellation, EOF exit'],
  [
    'diff-codegraph [repo] [--symbols N]',
    'same questions to ulsp and codegraph: Jaccard + triage lists',
  ],
  [
    'soak [minutes] [--repo r] [--clients N]',
    'one MCP process, concurrent clients, edit storm; RSS slope + p99',
  ],
  ['sandbox', 'the test binaries in a container with no compilers, git or network'],
  [
    'evals [--dry-run] [--suite s] [--arm a] [--limit N] [--model m]',
    'agent evals: grep-baseline / codegraph / ulsp arms',
  ],
  [
    'scip <corpus> --fixture <file> --candidates <file> [--baseline <file>]',
    'compare ulsp candidates against an offline SCIP fixture; ±0.01 baseline gate',
  ],
  ['all [repo...]', 'smoke on each (default 3), mcp on the first, diff-codegraph on the last'],
];

async function dispatch(cmd: string, args: string[]): Promise<number> {
  switch (cmd) {
    case 'corpus':
      return (await import('./corpus.ts')).corpusMain(args);
    case 'smoke':
      return (await import('./smoke.ts')).smokeMain(args);
    case 'mcp':
      return (await import('./mcp.ts')).mcpMain(args);
    case 'diff-codegraph':
      return (await import('./diff-codegraph.ts')).diffMain(args);
    case 'soak':
      return (await import('./soak.ts')).soakMain(args);
    case 'sandbox':
      return (await import('./sandbox.ts')).sandboxMain(args);
    case 'evals':
      return (await import('./evals/run.ts')).evalsMain(args);
    case 'scip':
      return scipMain(args);
    case 'all':
      return (await import('./all.ts')).allMain(args);
    default: {
      const width = Math.max(...COMMANDS.map(([c]) => c.length));
      console.log('usage: bin/qa <command>\n');
      for (const [c, what] of COMMANDS) console.log(`  ${c.padEnd(width)}  ${what}`);
      return cmd === 'help' || cmd === '--help' || cmd === '-h' ? 0 : 2;
    }
  }
}

if (import.meta.main) {
  const [cmd = 'help', ...args] = Bun.argv.slice(2);
  try {
    process.exit(await dispatch(cmd, args));
  } catch (e) {
    if (!(e instanceof QaError)) throw e;
    fail(e.message);
    process.exit(2);
  }
}

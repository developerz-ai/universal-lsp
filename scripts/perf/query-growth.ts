#!/usr/bin/env bun
/**
 * The query-cost gate: what one more indexed file adds to the cost of a query.
 *
 * A query opens the index and answers; only its cost per file grows with the
 * repository, and it did once without any PR check noticing: `ulsp symbol` read every
 * file's facts and became 30 times slower on a large one (#150). The macro bench saw
 * it on main, a day later.
 *
 * Each verb runs on two generated projects, FEW and MANY files, under callgrind. The
 * difference in instructions over the difference in files is the metric: it leaves out
 * the fixed cost of starting up, and it does not move with the machine's load, only by
 * some 15% between compilers. The bound is far above that, so a compiler update
 * needs no re-pin and a query that starts to read per file fails.
 *
 *   bun run scripts/perf/query-growth.ts [ulsp binary]      (default build/release/ulsp)
 */
import { mkdirSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';

import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok } from '../lib/log.ts';
import { planWorkers } from '../lib/mem-budget.ts';
import { runPool } from '../lib/pool.ts';
import { scratchDir } from '../lib/scratch.ts';

export const FEW = 100;
export const MANY = 800;
/**
 * Measured 2026-12-26: 20 300 to 34 300 over the verbs, within 1% between builds. To read each
 * file again adds 24 000; #150's `symbol` took 72 000 to 80 000.
 */
export const MAX_PER_FILE = 40_000;

/**
 * How old a file has to be when it is indexed for its time to prove what is in it (two seconds,
 * racy_window_ns): a younger one is read again by each command. That cost was half of what this
 * measured, or none, by how fast the machine was.
 */
export const SETTLED_MS = 2_200;

export interface Query {
  args: string[];
  /**
   * The field of `data` that holds the answer, and what a right one has in it: a row whose
   * `key` is exactly `value`, or `value` somewhere in a text (no `key`).
   */
  answer: { field: string; key?: string; value: string };
}

/** The read verbs an agent calls most, each about a symbol in the middle of the project. */
export const QUERIES: Query[] = [
  {
    args: ['symbol', 'Store50'],
    answer: { field: 'symbols', key: 'path', value: 'src/store_50.py' },
  },
  { args: ['search', 'store'], answer: { field: 'hits', key: 'path', value: 'src/store_0.py' } },
  {
    args: ['relations', 'build_50'],
    answer: { field: 'incoming', key: 'name', value: 'Store51.find_51' },
  },
  {
    args: ['impact', 'build_50'],
    answer: { field: 'dependents', key: 'name', value: 'Store51.find_51' },
  },
  { args: ['explore', 'Store50 find'], answer: { field: 'text', value: 'class Store50:' } },
];

/** File `i` of a project: a class, its methods and a function, calling into file `i - 1`. */
export function sourceFile(i: number): string {
  const p = Math.max(0, i - 1);
  return `from src.store_${p} import Store${p}, build_${p}


class Store${i}:
    """Holds record ${i}."""

    def find_${i}(self, key):
        return build_${p}(key)

    def save(self, key):
        return self.find_${i}(key)


def build_${i}(key):
    store = Store${i}()
    return store.save(key)
`;
}

export class QueryGrowthError extends Error {}

/** Instructions callgrind counted, from its summary on stderr. */
export function collected(stderr: string): number {
  const n = Number(/^==\d+== Collected : (\d+)$/m.exec(stderr)?.[1]);
  if (!Number.isInteger(n) || n <= 0)
    throw new QueryGrowthError(`callgrind reported no instruction count:\n${stderr}`);
  return n;
}

/** Throws unless `stdout` is a `--json` answer to `query`: a low count of no work proves nothing. */
export function checkAnswer({ args, answer }: Query, stdout: string): void {
  const { field, key, value } = answer;
  let got: unknown;
  try {
    got = (JSON.parse(stdout) as { data?: Record<string, unknown> }).data?.[field];
  } catch {
    // Not JSON: no answer, reported below with what was printed.
  }
  const right =
    key === undefined
      ? typeof got === 'string' && got.includes(value)
      : Array.isArray(got) && got.some((row) => row?.[key] === value);
  if (!right)
    throw new QueryGrowthError(
      `ulsp ${args.join(' ')} did not answer "${value}" in data.${field}: ${stdout.slice(0, 500) || '(empty)'}`,
    );
}

/** The instructions of `ulsp` with `query` in `root`, once its answer is the right one. */
export async function countAnswer(
  ulsp: string,
  query: Query,
  root: string,
  env: Record<string, string | undefined>,
): Promise<number> {
  const { args } = query;
  const callgrind = ['valgrind', '--tool=callgrind', '--callgrind-out-file=/dev/null'];
  const result = await run([...callgrind, ulsp, ...args, '--json'], root, env);
  if (result.code !== 0)
    throw new QueryGrowthError(`ulsp ${args.join(' ')} exited ${result.code}: ${result.stderr}`);
  checkAnswer(query, result.stdout);
  return collected(result.stderr);
}

export interface Growth {
  query: string;
  few: number;
  many: number;
  perFile: number;
}

export const growth = (query: string, few: number, many: number): Growth => ({
  query,
  few,
  many,
  perFile: Math.round((many - few) / (MANY - FEW)),
});

export const tooSteep = (rows: Growth[]) => rows.filter((row) => row.perFile > MAX_PER_FILE);

async function measure(ulsp: string): Promise<Growth[]> {
  using scratch = scratchDir('ulsp-query-growth-');
  // Its own cache and runtime directory: neither a stale index nor a running daemon answers.
  const env = {
    ...process.env,
    XDG_CACHE_HOME: `${scratch.dir}/cache`,
    XDG_RUNTIME_DIR: scratch.dir,
  };
  const roots = [FEW, MANY].map((files) => {
    const root = `${scratch.dir}/n${files}`;
    mkdirSync(`${root}/src`, { recursive: true });
    for (let i = 0; i < files; i++) writeFileSync(`${root}/src/store_${i}.py`, sourceFile(i));
    return root;
  });
  await Bun.sleep(SETTLED_MS);
  for (const root of roots) {
    const init = await run([ulsp, 'init', '--no-marker'], root, env);
    if (init.code !== 0)
      throw new QueryGrowthError(`ulsp init exited ${init.code}: ${init.stderr}`);
  }
  const jobs = QUERIES.flatMap((query) => roots.map((root) => ({ query, root })));
  const counts = await runPool(jobs, planWorkers().aux, ({ query, root }) =>
    countAnswer(ulsp, query, root, env),
  );
  return QUERIES.map(({ args }, i) =>
    growth(args.join(' '), counts[2 * i] ?? 0, counts[2 * i + 1] ?? 0),
  );
}

async function main(): Promise<number> {
  const { args } = cli({
    usage: 'bun run scripts/perf/query-growth.ts [ulsp binary]',
    about: 'Fail when a query costs too many instructions for each further indexed file.',
    args: [0, 1],
  });
  if (process.platform !== 'linux') {
    ok('query cost: not measured here, valgrind runs on Linux; CI measures it on every change');
    return 0;
  }
  if (Bun.which('valgrind') === null) {
    fail('query cost: valgrind is not installed. Fix: sudo apt install valgrind');
    return 1;
  }
  const rows = await measure(resolve(REPO_ROOT, args[0] ?? 'build/release/ulsp'));
  for (const { query, perFile, many } of rows)
    console.log(
      `   ${query.padEnd(20)} ${String(perFile).padStart(7)} instructions per file, ` +
        `${(many / 1e6).toFixed(0)}M for ${MANY} files`,
    );
  const steep = tooSteep(rows);
  if (steep.length === 0) {
    ok(`query cost: every verb within ${MAX_PER_FILE} instructions per indexed file`);
    return 0;
  }
  fail(
    `query cost: ${steep.map(({ query }) => `'${query}'`).join(', ')} over ${MAX_PER_FILE} ` +
      'instructions per indexed file, so it slows down as the repository grows. Something now ' +
      'reads or rebuilds per file what the index already stores. Find it: bin/dev profile ' +
      `${steep[0]?.query} --root <repo>`,
  );
  return 1;
}

if (import.meta.main) {
  try {
    process.exit(await main());
  } catch (error) {
    if (!(error instanceof QueryGrowthError)) throw error;
    fail(`query cost: ${error.message}`);
    process.exit(1);
  }
}

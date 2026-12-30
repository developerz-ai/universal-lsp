// Indexer macro bench (docs/engine/performance.md): runs the `ulsp` CLI
// against a corpus and reports the metrics the performance doc records.
//
//   bun run bench/index_bench.ts <corpus> --ulsp build/perf/ulsp \
//       [--settle-bench build/perf/tests/engine/index/engine_settle_bench] \
//       [--mcp-bench build/perf/tests/engine/mcp/engine_mcp_bench] \
//       [--search-bench build/perf/tests/analysis/analysis_search_bench] \
//       [--edit <file relative to the corpus>] [--query <name>] [--runs 5] \
//       [--name <corpus name>] [--json <out.json>]
//
// --mcp-bench: relations / impact at depth 5 and explore, p99 through the tool
// handlers on the corpus's warm index. --search-bench: symbol search over 1M
// synthetic symbols (corpus-independent: one matrix cell runs it).
//
// Linux only: the peak memory is GNU time's and the sizes are GNU du's, which macOS has not.
//
// The corpus is never written: its tracked files (or the whole tree, when it
// is not a git checkout) are copied into a scratch directory, the cache lives
// in a scratch XDG_CACHE_HOME, and every verb runs with --no-marker. Times are
// wall clock, spawn included; RSS is the peak resident set (`/usr/bin/time -f %M`). Macro
// numbers are a release trend, not an ordinary PR's gate (runner noise); the JSON is
// what `scripts/perf/gate.ts` compares with bench/baselines/<name>.json. The exception: a
// PR that touches the gate itself (bench/**, scripts/perf/**, perf.yml) runs perf.yml,
// whose comparison fails on a regression, so a re-pin is proven before it lands.
import { spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';

import { scratchDir } from '../scripts/lib/scratch.ts';

type Args = {
  corpus: string;
  name: string;
  ulsp: string;
  settleBench?: string;
  mcpBench?: string;
  searchBench?: string;
  edit?: string;
  query: string;
  runs: number;
  json?: string;
};

const USAGE =
  'usage: index_bench.ts <corpus> --ulsp <binary> [--settle-bench <binary>] ' +
  '[--mcp-bench <binary>] [--search-bench <binary>] [--edit <file>] ' +
  '[--query <name>] [--runs N] [--name <corpus name>] [--json <out.json>]';

function parse(argv: string[]): Args {
  const value = (flag: string) => {
    const at = argv.indexOf(flag);
    if (at < 0) return undefined;
    const v = argv[at + 1];
    if (v === undefined) throw new Error(`${flag} needs a value`);
    argv.splice(at, 2);
    return v;
  };
  const ulsp = value('--ulsp');
  const settleBench = value('--settle-bench');
  const mcpBench = value('--mcp-bench');
  const searchBench = value('--search-bench');
  const edit = value('--edit');
  const query = value('--query') ?? 'main';
  const runs = Number(value('--runs') ?? '5');
  const name = value('--name');
  const json = value('--json');
  if (argv.length !== 1 || !ulsp) throw new Error(USAGE);
  if (!Number.isInteger(runs) || runs < 1)
    throw new Error(`--runs ${runs}: pass a positive integer`);
  const corpus = resolve(argv[0]);
  return {
    corpus,
    name: name ?? basename(corpus),
    ulsp: resolve(ulsp),
    settleBench: settleBench && resolve(settleBench),
    mcpBench: mcpBench && resolve(mcpBench),
    searchBench: searchBench && resolve(searchBench),
    edit,
    query,
    runs,
    json: json && resolve(json),
  };
}

type Run = { seconds: number; rssKb: number; stdout: string };

const hasTime = process.platform === 'linux' && existsSync('/usr/bin/time');

/**
 * What `cmd` printed and took. Any failure ends the bench: `ulsp` exits with 1 where nothing has
 * the name it was asked for, and the time of no answer would pass the gate, as an improvement.
 */
export function run(cmd: string[], env: Record<string, string>): Run {
  const argv = hasTime ? ['/usr/bin/time', '-f', '__BENCH__ %e %M', ...cmd] : cmd;
  const start = performance.now();
  const r = spawnSync(argv[0], argv.slice(1), {
    env: { ...process.env, ...env },
    encoding: 'utf8',
    maxBuffer: 1 << 28,
  });
  const wall = (performance.now() - start) / 1000;
  if (r.error) throw r.error;
  const line = (r.stderr ?? '').split('\n').find((l) => l.startsWith('__BENCH__'));
  // Wall clock from here: /usr/bin/time's %e has a 10 ms resolution.
  const rss = line ? line.split(' ')[2] : undefined; // not known: the gate says `missing`
  if (r.status !== 0) throw new Error(`${cmd.join(' ')} exited ${r.status}: ${r.stderr}`);
  return { seconds: wall, rssKb: Number(rss), stdout: r.stdout ?? '' };
}

function median(xs: number[]): number {
  const s = [...xs].sort((a, b) => a - b);
  return s[Math.floor(s.length / 2)];
}

function copyCorpus(from: string, to: string) {
  const git = spawnSync('git', ['-C', from, 'ls-files', '-z'], {
    encoding: 'utf8',
    maxBuffer: 1 << 28,
  });
  if (git.status === 0 && git.stdout.length > 0) {
    for (const rel of git.stdout.split('\0').filter(Boolean)) {
      const src = join(from, rel);
      if (!existsSync(src)) continue; // deleted in the worktree
      const dst = join(to, rel);
      mkdirSync(join(dst, '..'), { recursive: true });
      cpSync(src, dst, { dereference: false });
    }
    for (const ignore of ['.gitignore']) {
      if (existsSync(join(from, ignore))) cpSync(join(from, ignore), join(to, ignore));
    }
    return;
  }
  cpSync(from, to, { recursive: true });
}

function duBytes(dir: string): number {
  const r = spawnSync('du', ['-sb', dir], { encoding: 'utf8' });
  return Number((r.stdout ?? '0').split('\t')[0]);
}

/**
 * A line comment in the file's language, so an edit stays a comment-only save
 * (a `//` in Python would time error recovery instead). Mirrors
 * tests/engine/index/settle_bench.cpp.
 */
export function commentFor(file: string): string {
  const ext = file.slice(file.lastIndexOf('.'));
  if (['.py', '.rb', '.sh', '.yaml', '.yml', '.toml', '.pl', '.r', '.ex'].includes(ext)) return '#';
  return ['.lua', '.sql', '.hs'].includes(ext) ? '--' : '//';
}

/** Throws unless `ulsp sync` printed that it took in the one file that was edited. */
export function checkTakenIn(stdout: string) {
  if (!/^changed 1 files$/m.test(stdout))
    throw new Error(`no sync took in the edit, so its time says nothing: ${stdout || '(empty)'}`);
}

/** The metric names bench/baselines/*.json pin (scripts/perf/gate.ts). */
export type Metrics = Record<string, number>;

const mb = (kb: number) => Math.round(kb / 102.4) / 10;
const mbOfBytes = (bytes: number) => Math.round(bytes / 1e4) / 100;
const msOf = (s: number) => Math.round(s * 1e4) / 10;

/** A bench binary's `json {...}` line. */
export function jsonLine(bench: string, stdout: string): Metrics {
  const line = stdout.split('\n').find((l) => l.startsWith('json '));
  if (!line) throw new Error(`${basename(bench)} printed no json line:\n${stdout}`);
  return JSON.parse(line.slice(5)) as Metrics;
}

/**
 * analysis_search_bench's table: the p99 of exact lookup, and the worse of the
 * two fuzzy rows (spec §13: exact <= 0.5 ms, fuzzy p99 <= 5 ms at 1M symbols).
 */
export function searchMetrics(stdout: string): Metrics {
  const p99 = (row: string) => {
    const line = stdout.split('\n').find((l) => l.startsWith(row));
    const cols = line?.slice(row.length).trim().split(/\s+/).map(Number) ?? [];
    if (cols.length !== 3 || cols.some((c) => !Number.isFinite(c))) {
      throw new Error(`analysis_search_bench printed no "${row}" row:\n${stdout}`);
    }
    return cols[1] as number;
  };
  return {
    search_exact_p99_ms: p99('exact lookup'),
    search_fuzzy_p99_ms: Math.max(p99('fuzzy fragment'), p99('fuzzy typo')),
  };
}

function measure(args: Args, corpus: string, env: Record<string, string>, xdg: string) {
  const ulsp = (...rest: string[]) => [args.ulsp, ...rest];
  const metrics: Metrics = {};
  metrics.binary_mb = mbOfBytes(statSync(args.ulsp).size);
  const source = duBytes(corpus);
  metrics.source_mb = mbOfBytes(source);

  const init = run(ulsp('init', corpus, '--no-marker'), env);
  metrics.cold_init_ms = msOf(init.seconds);
  metrics.cold_init_rss_mb = mb(init.rssKb);
  const cache = duBytes(xdg);
  metrics.cache_mb = mbOfBytes(cache);
  metrics.cache_ratio = Math.round((cache / source) * 1000) / 1000;

  const noop = Array.from({ length: args.runs }, () =>
    run(ulsp('sync', corpus, '--no-marker'), env),
  );
  metrics.noop_sync_ms = msOf(median(noop.map((r) => r.seconds)));

  for (const verb of ['search', 'symbol', 'relations', 'impact']) {
    const rs = Array.from({ length: args.runs }, () =>
      run(ulsp(verb, args.query, '--root', corpus), env),
    );
    metrics[`warm_${verb}_ms`] = msOf(median(rs.map((r) => r.seconds)));
    metrics[`warm_${verb}_rss_mb`] = mb(Math.max(...rs.map((r) => r.rssKb)));
  }

  if (args.mcpBench) {
    const tools = jsonLine(args.mcpBench, run([args.mcpBench, corpus, '200'], env).stdout);
    if (tools.tool_errors !== 0) {
      throw new Error(`engine_mcp_bench: ${tools.tool_errors} tool calls answered an error`);
    }
    delete tools.tool_errors;
    Object.assign(metrics, tools);
  }

  if (args.edit) {
    const file = join(corpus, args.edit);
    const original = readFileSync(file, 'utf8');
    const before = duBytes(xdg);
    const syncs: Run[] = [];
    for (let i = 0; i < Math.max(3, Math.min(args.runs, 5)); i++) {
      writeFileSync(file, `${original}\n${commentFor(file)} bench edit ${i}\n`);
      const sync = run(ulsp('sync', corpus, '--no-marker'), env);
      checkTakenIn(sync.stdout);
      syncs.push(sync);
    }
    writeFileSync(file, original);
    run(ulsp('sync', corpus, '--no-marker'), env);
    metrics.edit_sync_ms = msOf(median(syncs.map((r) => r.seconds)));
    metrics.edit_sync_rss_mb = mb(Math.max(...syncs.map((r) => r.rssKb)));
    metrics.cache_after_edits_mb = mbOfBytes(duBytes(xdg));
    metrics.cache_growth_mb = mbOfBytes(duBytes(xdg) - before);
    if (args.settleBench) {
      const s = run([args.settleBench, corpus, args.edit, '40'], env);
      Object.assign(metrics, jsonLine(args.settleBench, s.stdout));
      // spec §13: a full index <= 8 s per 1M LOC (the lines the index parsed).
      // Under 1k lines the ratio is the process's fixed cost, not a rate: omitted.
      const kloc = metrics.indexed_kloc ?? 0;
      if (kloc >= 1) {
        metrics.cold_init_ms_per_mloc = Math.round(metrics.cold_init_ms / (kloc / 1e3));
      }
    }
  }
  if (args.searchBench) {
    Object.assign(metrics, searchMetrics(run([args.searchBench], env).stdout));
  }
  return metrics;
}

function main() {
  if (process.platform !== 'linux')
    throw new Error('index_bench.ts is for Linux only: it reads GNU time and GNU du');
  const args = parse(process.argv.slice(2));
  using scratch = scratchDir('ulsp-bench-');
  const corpus = join(scratch.dir, 'corpus');
  const xdg = join(scratch.dir, 'xdg');
  copyCorpus(args.corpus, corpus);
  // What was written before, a build or this copy, goes to the disk now. An edit ends in an
  // fsync, which waits for it: ripgrep, measured right after CI's build, took 84 to 371 ms.
  run(['sync'], {});
  const metrics = measure(args, corpus, { XDG_CACHE_HOME: xdg }, xdg);
  const result = { corpus: args.name, query: args.query, edit: args.edit ?? null, metrics };
  if (args.json) writeFileSync(args.json, `${JSON.stringify(result, null, 2)}\n`);
  console.log(`corpus: ${args.name}\n\n| metric | value |\n| --- | --- |`);
  for (const [k, v] of Object.entries(metrics)) console.log(`| ${k} | ${v} |`);
}

if (import.meta.main) main();

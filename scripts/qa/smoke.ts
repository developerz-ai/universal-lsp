/**
 * `bin/qa smoke [repo...]` — index real repositories end to end through the CLI and
 * check the answers against docs/engine/performance.md. Each repo is copied into a
 * scratch dir first; the engine cache lives there too. Prints a table, writes JSON
 * to tmp/qa/<date>/smoke-<repo>.json, exits 1 when any check fails.
 */
import { appendFileSync, mkdirSync, rmSync } from 'node:fs';
import { cpus } from 'node:os';
import { join } from 'node:path';

import { ok, step, warn } from '../lib/log.ts';
import type { Baseline } from '../perf/gate.ts';
import { resolveTarget, type Target } from './corpus.ts';
import { REPO_ROOT, reportDir, Scratch, ulspBin } from './lib/paths.ts';
import { sampleSymbols } from './lib/sample.ts';
import { median } from './lib/stats.ts';
import { markdownTable, mib, ms } from './lib/table.ts';
import { at, type Call, type Ctx, num, ulsp } from './lib/ulsp.ts';
import { census, languageOf, snapshotTree } from './lib/workspace.ts';
import {
  agreed,
  answered,
  type Check,
  evaluate,
  impactProbeProblem,
  parseSmokeBaseline,
  type QueryRun,
  type SmokeMeasure,
  samplesOf,
  smokeCorpus,
} from './smoke-checks.ts';

export interface SmokeReport {
  repo: string;
  pin: string;
  measure: SmokeMeasure;
  checks: Check[];
  picked: string[];
}

const DEFAULT_REPOS = ['universal-lsp'];
/** Generous: a hung engine must end the run, but a slow one must still be measured. */
const CALL_TIMEOUT_MS = 15 * 60_000;
/** Runs of each timed step; the budgets gate the median (smoke-checks.ts, Samples). Odd. */
const SAMPLES = 5;

const changedBy = (c: Call) => num(at(c.envelope?.data, 'changed'));
const firstProblem = (calls: Call[]) => calls.find((c) => c.problem)?.problem ?? null;

/** `init` from nothing, `n` times, each in a cache of its own that is dropped after. */
async function coldInits(ctx: Ctx, n: number): Promise<Call[]> {
  const calls: Call[] = [];
  for (let i = 0; i < n; i++) {
    const cacheHome = join(ctx.scratch, `cold-cache-${i}`);
    mkdirSync(cacheHome);
    calls.push(await ulsp({ ...ctx, cacheHome }, 'init'));
    rmSync(cacheHome, { recursive: true, force: true });
  }
  return calls;
}

/** Where a corpus's smoke baseline lives; `the pinned manifest` test holds every nightly row to one. */
export const smokeBaselineFile = (repo: string) =>
  join(REPO_ROOT, 'bench', 'baselines', 'smoke', `${repo}.json`);

/** The target's smoke baseline, or null when it has none (self, local and path targets). */
async function smokeBaseline(target: Target): Promise<Baseline | null> {
  const file = Bun.file(smokeBaselineFile(target.name));
  if (!(await file.exists())) return null;
  return parseSmokeBaseline(
    await file.json(),
    smokeBaselineFile(target.name),
    smokeCorpus(target.name, target.pin),
  );
}

/** Ground the default impact check independently of which corpus symbols rank highest. */
async function probeImpact(ctx: Ctx): Promise<string | null> {
  const root = join(ctx.scratch, 'impact-probe');
  mkdirSync(root);
  await Bun.write(
    join(root, 'calls.py'),
    'class Alpha:\n    def fetch(self):\n        return 1\n\n' +
      'class Beta:\n    def fetch(self):\n        return 2\n\n' +
      'def proven():\n    return Alpha.fetch(Alpha())\n\n' +
      'def guessed(x):\n    return x.fetch()\n',
  );
  const probe = { ...ctx, root };
  const init = await ulsp(probe, 'init');
  if (init.problem) return `impact fixture init: ${init.problem}`;
  const impact = await ulsp(probe, 'impact', ['Alpha.fetch', '--depth', '1']);
  return impact.problem ?? impactProbeProblem(impact.envelope?.data);
}

export async function smokeRepo(target: Target): Promise<SmokeReport> {
  // Read before measuring: a stale or malformed baseline fails in seconds, not after init.
  const baseline = await smokeBaseline(target);
  using scratch = new Scratch(`smoke-${target.name}`);
  const tree = join(scratch.dir, 'tree');
  step(`${target.name}: copying ${target.root}${target.subdir ? `/${target.subdir}` : ''}`);
  const { root, files } = await snapshotTree(target.root, tree, target.subdir);
  const ctx: Ctx = {
    bin: ulspBin(),
    root,
    cacheHome: scratch.cacheHome,
    scratch: scratch.dir,
    timeoutMs: CALL_TIMEOUT_MS,
  };
  const langs = census(root, files);

  step(`${target.name}: init (${files.length} files)`);
  // The last one fills the cache every later step reads.
  const inits = await coldInits(ctx, SAMPLES - 1);
  const init = await ulsp(ctx, 'init');
  inits.push(init);
  const status = await ulsp(ctx, 'status');
  const noops: Call[] = [];
  for (let i = 0; i < SAMPLES; i++) noops.push(await ulsp(ctx, 'sync'));

  step(`${target.name}: sampling top-PageRank symbols`);
  const sample = await sampleSymbols(ctx, files, 3);

  const editFile = sample.picked[0]?.path ?? files.find((f) => languageOf(f));
  const edits: Call[] = [];
  for (let i = 0; editFile && i < SAMPLES; i++) {
    appendFileSync(join(root, editFile), '\n');
    edits.push(await ulsp(ctx, 'sync'));
  }

  step(`${target.name}: query mix on ${sample.picked.map((p) => p.name).join(', ') || 'nothing'}`);
  const queries: QueryRun[] = [];
  const ask = async (verb: string, args: string[], mayBeEmpty = false) => {
    const c = await ulsp(ctx, verb, args, verb === 'path' ? ['ok', 'false'] : ['ok']);
    queries.push({
      verb,
      args,
      ms: c.timed.ms,
      nonEmpty: answered(verb, c.envelope?.data),
      mayBeEmpty,
      problem: c.problem,
    });
  };
  for (const p of sample.picked) {
    await ask('search', [p.name.split(/::|\./).at(-1) ?? p.name, '--limit', '10']);
    await ask('symbol', [p.handle]);
    // PageRank does not prove that the graph has any certain edges for this symbol.
    await ask('relations', [p.handle], true);
    await ask('impact', [p.handle, '--depth', '3', '--limit', '50'], true);
  }
  const [a, b] = sample.picked;
  if (a && b) await ask('path', [a.handle, b.handle], true);

  const measure: SmokeMeasure = {
    census: langs,
    init: {
      ...samplesOf(inits.map((c) => c.timed)),
      // The peak of every run: RSS is not wall-clock noise, so the worst one counts.
      rssKib: inits.some((c) => c.timed.rssKib === null)
        ? null
        : Math.max(...inits.map((c) => c.timed.rssKib ?? 0)),
      data: init.envelope?.data,
      problem: firstProblem(inits),
    },
    status: { data: status.envelope?.data, problem: status.problem },
    noopSync: {
      ...samplesOf(noops.map((c) => c.timed)),
      changed: agreed(noops.map(changedBy), 0),
      problem: firstProblem(noops),
    },
    editSync: {
      ...samplesOf((editFile ? edits : noops).map((c) => c.timed)),
      changed: editFile ? agreed(edits.map(changedBy), 1) : null,
      problem: firstProblem(edits),
    },
    cpu: cpus()[0]?.model ?? 'unknown',
    queries,
    sampleProblems: sample.problems,
    impactProblem: await probeImpact(ctx),
  };
  return {
    repo: target.name,
    pin: target.pin,
    measure,
    checks: evaluate(measure, baseline),
    picked: sample.picked.map((p) => `${p.name} ${p.handle} (${p.path}:${p.line})`),
  };
}

const SUMMARY_HEADERS = [
  'repo',
  'files',
  'LOC',
  'symbols',
  'init',
  'init RSS',
  'idx/src',
  'no-op sync',
  'edit sync',
  'query p50',
  'query max',
  'pass/fail/gap',
];

export function summaryRow(r: SmokeReport): Array<string | number | null> {
  const m = r.measure;
  const loc = Object.values(m.census).reduce((s, c) => s + c.loc, 0);
  const bytes = Object.values(m.census).reduce((s, c) => s + c.bytes, 0);
  const cp = num(at(m.init.data, 'checkpoint_bytes'));
  const qms = m.queries.map((q) => q.ms);
  const count = (v: string) => r.checks.filter((c) => c.verdict === v).length;
  return [
    r.repo,
    num(at(m.init.data, 'index', 'files')),
    loc,
    num(at(m.init.data, 'index', 'symbols')),
    ms(m.init.ms),
    mib(m.init.rssKib),
    cp !== null && bytes ? `${(cp / bytes).toFixed(2)}×` : null,
    ms(m.noopSync.ms),
    ms(m.editSync.ms),
    qms.length ? ms(median(qms)) : null,
    qms.length ? ms(Math.max(...qms)) : null,
    `${count('pass')}/${count('fail')}/${count('gap')}`,
  ];
}

export function smokeTables(reports: SmokeReport[]): string {
  const parts = [markdownTable(SUMMARY_HEADERS, reports.map(summaryRow))];
  for (const r of reports) {
    parts.push(
      `\n**${r.repo}** (${r.pin}) on ${r.measure.cpu} — sampled: ${r.picked.join('; ') || 'none'}\n`,
      markdownTable(
        ['check', 'verdict', 'detail'],
        r.checks.map((c) => [c.name, c.verdict, c.detail]),
      ),
    );
  }
  return parts.join('\n');
}

export async function smokeMain(args: string[]): Promise<number> {
  const specs = args.length ? args : DEFAULT_REPOS;
  const out = reportDir(new Date());
  const reports: SmokeReport[] = [];
  for (const spec of specs) {
    const report = await smokeRepo(await resolveTarget(spec));
    await Bun.write(join(out, `smoke-${report.repo}.json`), `${JSON.stringify(report, null, 2)}\n`);
    reports.push(report);
  }
  console.log(`\n${smokeTables(reports)}\n`);
  const failed = reports.flatMap((r) => r.checks.filter((c) => c.verdict === 'fail'));
  if (failed.length) warn(`${failed.length} failed checks — JSON in ${out}`);
  else ok(`smoke clean — JSON in ${out}`);
  return failed.length ? 1 : 0;
}

/**
 * `bin/qa smoke [repo...]` — index real repositories end to end through the CLI and
 * check the answers against docs/engine/performance.md. Each repo is copied into a
 * scratch dir first; the engine cache lives there too. Prints a table, writes JSON
 * to tmp/qa/<date>/smoke-<repo>.json, exits 1 when any check fails.
 */
import { appendFileSync } from 'node:fs';
import { join } from 'node:path';

import { ok, step, warn } from '../lib/log.ts';
import { type CorpusRepo, loadManifest } from './corpus-manifest.ts';
import { resolveTarget, type Target } from './corpus.ts';
import { reportDir, Scratch, ulspBin } from './lib/paths.ts';
import { sampleSymbols } from './lib/sample.ts';
import { median } from './lib/stats.ts';
import { markdownTable, mib, ms } from './lib/table.ts';
import { at, type Ctx, num, ulsp } from './lib/ulsp.ts';
import { census, languageOf, snapshotTree } from './lib/workspace.ts';
import {
  answered,
  baselineKey,
  type Check,
  evaluate,
  type QueryRun,
  type SmokeBaselines,
  type SmokeMeasure,
} from './smoke-checks.ts';

export interface SmokeReport {
  repo: string;
  pin: string;
  measure: SmokeMeasure;
  checks: Check[];
  picked: string[];
}

const BASELINES_PATH = `${import.meta.dir}/smoke-baselines.json`;

const DEFAULT_REPOS = ['universal-lsp'];

/**
 * Baseline for a pinned nightly corpus. `Target.pin` is `tag@commit` for fetched
 * rows; self, local and path runs have no stable pin and keep the spec ceilings.
 * A nightly row with no baseline fails loudly instead of silently falling back to
 * a spec target the corpus cannot meet.
 */
function baselineFor(target: Target, baselines: SmokeBaselines, nightly: boolean) {
  const commit = target.pin.split('@')[1];
  if (!commit || !nightly) return undefined;
  const key = baselineKey(target.name, commit);
  const baseline = baselines[key];
  if (!baseline) {
    throw new Error(
      `no smoke baseline for ${key}; add a pinned row to ${BASELINES_PATH} ` +
        `using the nightly's measured values`,
    );
  }
  return baseline;
}

/** Generous: a hung engine must end the run, but a slow one must still be measured. */
const CALL_TIMEOUT_MS = 15 * 60_000;

export async function smokeRepo(target: Target): Promise<SmokeReport> {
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
  const init = await ulsp(ctx, 'init');
  const status = await ulsp(ctx, 'status');
  const noop = await ulsp(ctx, 'sync');

  step(`${target.name}: sampling top-PageRank symbols`);
  const sample = await sampleSymbols(ctx, files, 3);

  const editFile = sample.picked[0]?.path ?? files.find((f) => languageOf(f));
  let edit = noop;
  if (editFile) {
    appendFileSync(join(root, editFile), '\n');
    edit = await ulsp(ctx, 'sync');
  }

  step(`${target.name}: query mix on ${sample.picked.map((p) => p.name).join(', ') || 'nothing'}`);
  const queries: QueryRun[] = [];
  const ask = async (verb: string, args: string[], mayBeEmpty = false) => {
    const c = await ulsp(ctx, verb, args, mayBeEmpty ? ['ok', 'false'] : ['ok']);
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
    await ask('relations', [p.handle]);
    await ask('impact', [p.handle, '--depth', '3', '--limit', '50']);
  }
  const [a, b] = sample.picked;
  if (a && b) await ask('path', [a.handle, b.handle], true);

  const nightly =
    (await loadManifest()).repos.find(
      (r: CorpusRepo) => r.name === target.name,
    )?.nightly === true;
  const baselines = (await Bun.file(BASELINES_PATH).json()) as SmokeBaselines;
  const baseline = baselineFor(target, baselines, nightly);
  const measure: SmokeMeasure = {
    census: langs,
    init: {
      ms: init.timed.ms,
      rssKib: init.timed.rssKib,
      data: init.envelope?.data,
      problem: init.problem,
    },
    status: { data: status.envelope?.data, problem: status.problem },
    noopSync: {
      ms: noop.timed.ms,
      changed: num(at(noop.envelope?.data, 'changed')),
      problem: noop.problem,
    },
    editSync: {
      ms: edit.timed.ms,
      changed: editFile ? num(at(edit.envelope?.data, 'changed')) : null,
      problem: edit.problem,
    },
    queries,
    sampleProblems: sample.problems,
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
      `\n**${r.repo}** (${r.pin}) — sampled: ${r.picked.join('; ') || 'none'}\n`,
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

/**
 * `bin/qa diff-codegraph [repo] [--symbols N]` — differential QA against codegraph,
 * the tool ulsp replaces. Same questions (callers / callees / impact / search) for N
 * symbols sampled by PageRank, compared as reached-symbol and reached-file sets.
 * Every difference lands in the JSON for triage: ours wrong, theirs wrong, or both
 * acceptable (plan 101 slice 22).
 *
 * DEV-TIME ONLY: codegraph is never a runtime or gate dependency. Skips cleanly when
 * it is not installed. Each tool gets its own scratch copy — codegraph's `init`
 * writes `.codegraph/` into the tree it indexes, and must never touch a real repo.
 */
import {
  appendFileSync,
  existsSync,
  readdirSync,
  readFileSync,
  readlinkSync,
  realpathSync,
} from 'node:fs';
import { join } from 'node:path';

import { has, run } from '../lib/cmd.ts';
import { ok, step, warn } from '../lib/log.ts';
import {
  type Comparison,
  compare,
  fromCodegraph,
  fromUlsp,
  parseCodegraph,
  type QueryKind,
  shortName,
} from './compare.ts';
import { resolveTarget, type Target } from './corpus.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { trackAll } from './lib/checkout.ts';
import { reportDir, Scratch, ulspBin } from './lib/paths.ts';
import { type Timed, timed } from './lib/proc.ts';
import { sampleSymbols } from './lib/sample.ts';
import { median } from './lib/stats.ts';
import { markdownTable, mib, ms } from './lib/table.ts';
import { type Ctx, ulsp } from './lib/ulsp.ts';
import { copyFiles, languageOf, snapshotIdentity, snapshotTree } from './lib/workspace.ts';

const KINDS: QueryKind[] = ['callers', 'callees', 'impact', 'search'];
const TIMEOUT_MS = 30 * 60_000;

export interface DiffReport {
  repo: string;
  commit?: string | null;
  sourceSha256?: string;
  codegraph?: string;
  skipped?: string;
  timing: Array<{ step: string; ulsp: number | null; codegraph: number | null }>;
  rss: { ulsp: number | null; codegraph: number | null };
  perKind: Record<
    string,
    { symbolJ: number; fileJ: number; oursOnly: number; theirsOnly: number; n: number }
  >;
  triage: Array<{ symbol: string; kind: QueryKind } & Comparison>;
  problems: string[];
}

/** codegraph may leave helper processes behind; end any whose cwd or argv is in `dir`. */
function reapUnder(dir: string): number {
  let n = 0;
  for (const pid of readdirSync('/proc').filter((p) => /^\d+$/.test(p))) {
    try {
      const cmd = readFileSync(`/proc/${pid}/cmdline`, 'utf8');
      const cwd = readlinkSync(`/proc/${pid}/cwd`);
      if (cwd.startsWith(dir) || cmd.includes(dir)) {
        process.kill(Number(pid), 'SIGTERM');
        n++;
      }
    } catch {
      // gone already, or not ours to read
    }
  }
  return n;
}

export async function targetCommit(target: Target): Promise<string | null> {
  if (target.revision) return target.revision;
  const toplevel = await run(['git', 'rev-parse', '--show-toplevel'], target.root);
  if (toplevel.code !== 0 || realpathSync(toplevel.stdout.trim()) !== realpathSync(target.root)) {
    return null;
  }
  const head = await run(['git', 'rev-parse', '--verify', 'HEAD'], target.root);
  return head.code === 0 ? head.stdout.trim() || null : null;
}

export async function diffRepo(target: Target, symbols: number): Promise<DiffReport> {
  const report: DiffReport = {
    repo: target.name,
    timing: [],
    rss: { ulsp: null, codegraph: null },
    perKind: {},
    triage: [],
    problems: [],
  };
  if (!(await has('codegraph'))) {
    report.skipped = 'codegraph is not installed';
    return report;
  }
  using scratch = new Scratch(`diff-${target.name}`);
  const ours = await snapshotTree(target.root, join(scratch.dir, 'ulsp'), target.subdir);
  const theirs = join(scratch.dir, 'codegraph', target.subdir ?? '');
  copyFiles(ours.root, ours.files, theirs);
  if (existsSync(join(target.root, '.git'))) await trackAll(theirs); // as snapshotTree() has ours
  report.sourceSha256 = await snapshotIdentity(ours.root, ours.files);
  report.commit = await targetCommit(target);
  const version = await run(['codegraph', '--version']);
  if (version.code !== 0 || !version.stdout.trim()) {
    report.problems.push('codegraph --version did not report a version');
    return report;
  }
  report.codegraph = version.stdout.trim();
  const ctx: Ctx = {
    bin: ulspBin(),
    root: ours.root,
    cacheHome: scratch.cacheHome,
    scratch: scratch.dir,
    timeoutMs: TIMEOUT_MS,
  };
  const cg = (args: string[]): Promise<Timed> =>
    timed(['codegraph', ...args], {
      cwd: theirs,
      scratch: scratch.dir,
      timeoutMs: TIMEOUT_MS,
    });
  const note = (who: string, t: Timed, what: string) => {
    if (t.code !== 0 || t.signal || t.timedOut) {
      report.problems.push(
        `${who} ${what}: exit ${t.code}${t.signal ? ` ${t.signal}` : ''} ${t.stderr.trim().slice(0, 200)}`,
      );
    }
  };

  step(`${target.name}: init (ulsp, codegraph)`);
  const ui = await ulsp(ctx, 'init');
  if (ui.problem) report.problems.push(`ulsp init: ${ui.problem}`);
  const ci = await cg(['init', '-y', theirs]);
  note('codegraph', ci, 'init');
  report.rss = { ulsp: ui.timed.rssKib, codegraph: ci.rssKib };
  report.timing.push({ step: 'init', ulsp: ui.timed.ms, codegraph: ci.ms });

  const us = await ulsp(ctx, 'sync');
  const cs = await cg(['sync', theirs]);
  note('codegraph', cs, 'sync');
  report.timing.push({ step: 'no-op sync', ulsp: us.timed.ms, codegraph: cs.ms });

  const edit = ours.files.find((f) => languageOf(f));
  if (edit) {
    appendFileSync(join(ours.root, edit), '\n');
    appendFileSync(join(theirs, edit), '\n');
    const ue = await ulsp(ctx, 'sync');
    const ce = await cg(['sync', theirs]);
    note('codegraph', ce, 'edit sync');
    report.timing.push({ step: 'one-file edit sync', ulsp: ue.timed.ms, codegraph: ce.ms });
  }

  step(`${target.name}: sampling ${symbols} symbols`);
  const sample = await sampleSymbols(ctx, ours.files, symbols);
  report.problems.push(...sample.problems);
  const qms: Record<string, { ulsp: number[]; codegraph: number[] }> = {};
  for (const p of sample.picked) {
    const short = shortName(p.name);
    const subject = `${p.path}#${short}`;
    for (const kind of KINDS) {
      const args =
        kind === 'callers' || kind === 'callees'
          ? {
              u: ['relations', p.handle, '--limit', '500'],
              c: [kind, short, '-f', p.path, '-l', '500'],
            }
          : kind === 'impact'
            ? {
                u: ['impact', p.handle, '--depth', '2', '--limit', '500'],
                c: ['impact', short, '-f', p.path, '-d', '2'],
              }
            : { u: ['search', short, '--limit', '10'], c: ['query', short, '-l', '10'] };
      const [verb, ...rest] = args.u;
      const u = await ulsp(ctx, verb as string, rest);
      if (u.problem) report.problems.push(`ulsp ${args.u.join(' ')}: ${u.problem}`);
      const c = await cg([...args.c, '--json', '-p', theirs]);
      note('codegraph', c, args.c.join(' '));
      const bucket = qms[kind] ?? { ulsp: [], codegraph: [] };
      qms[kind] = bucket;
      bucket.ulsp.push(u.timed.ms);
      bucket.codegraph.push(c.ms);
      const keep = kind === 'search' ? undefined : subject;
      report.triage.push({
        symbol: `${p.name} (${p.path}:${p.line})`,
        kind,
        ...compare(
          fromUlsp(kind, u.envelope?.data, keep),
          fromCodegraph(kind, parseCodegraph(c.stdout), keep),
        ),
      });
    }
  }
  for (const kind of KINDS) {
    const rows = report.triage.filter((t) => t.kind === kind);
    if (!rows.length) continue;
    const mean = (f: (t: Comparison) => number) => rows.reduce((s, t) => s + f(t), 0) / rows.length;
    report.perKind[kind] = {
      symbolJ: mean((t) => t.symbolJaccard),
      fileJ: mean((t) => t.fileJaccard),
      oursOnly: rows.reduce((s, t) => s + t.oursOnly.length, 0),
      theirsOnly: rows.reduce((s, t) => s + t.theirsOnly.length, 0),
      n: rows.length,
    };
    const q = qms[kind];
    if (q)
      report.timing.push({
        step: `${kind} (median)`,
        ulsp: median(q.ulsp),
        codegraph: median(q.codegraph),
      });
  }
  const reaped = reapUnder(scratch.dir);
  if (reaped) warn(`ended ${reaped} leftover codegraph process(es) under the scratch dir`);
  return report;
}

export function diffTables(r: DiffReport): string {
  if (r.skipped) return `**diff-codegraph — ${r.repo}**: skipped (${r.skipped})`;
  const parts = [
    `**diff-codegraph — ${r.repo}** (peak init RSS: ulsp ${mib(r.rss.ulsp)}, codegraph ${mib(r.rss.codegraph)})\n`,
    markdownTable(
      ['step', 'ulsp', 'codegraph'],
      r.timing.map((t) => [t.step, ms(t.ulsp), ms(t.codegraph)]),
    ),
    '',
    markdownTable(
      ['query', 'symbols', 'symbol Jaccard', 'file Jaccard', 'ours-only', 'theirs-only'],
      Object.entries(r.perKind).map(([k, v]) => [
        k,
        v.n,
        v.symbolJ,
        v.fileJ,
        v.oursOnly,
        v.theirsOnly,
      ]),
    ),
  ];
  const worst = [...r.triage].sort((a, b) => a.symbolJaccard - b.symbolJaccard).slice(0, 5);
  if (worst.length) {
    parts.push('\nLowest agreement (full lists in the JSON):\n');
    for (const t of worst) {
      parts.push(
        `- ${t.kind} ${t.symbol}: J=${t.symbolJaccard.toFixed(2)}; ours-only ${t.oursOnly.slice(0, 4).join(', ') || '—'}; theirs-only ${t.theirsOnly.slice(0, 4).join(', ') || '—'}`,
      );
    }
  }
  if (r.problems.length) parts.push(`\nProblems: ${r.problems.slice(0, 5).join('; ')}`);
  return parts.join('\n');
}

export async function diffMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--symbols']);
  const n = intFlag(p, '--symbols', 8);
  const spec = p.positional[0] ?? 'universal-lsp';
  const report = await diffRepo(await resolveTarget(spec), n);
  const out = reportDir(new Date());
  await Bun.write(
    join(out, `diff-codegraph-${report.repo}.json`),
    `${JSON.stringify(report, null, 2)}\n`,
  );
  console.log(`\n${diffTables(report)}\n`);
  if (report.skipped) warn(report.skipped);
  else ok(`differential written to ${out}`);
  return report.problems.length ? 1 : 0;
}

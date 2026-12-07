/**
 * `bin/qa soak [minutes] [--repo name] [--clients N]` — one runner-mode MCP process
 * under concurrent scripted clients while an edit storm rewrites a scratch copy and
 * `ulsp sync` integrates it (the out-of-editor path, docs/engine/filesystem-changes.md).
 * RSS is sampled every 5 s. Passes when RSS is flat, nothing broke the protocol,
 * and the tool-call p99 is within budget (plan 101 slice 22 §Soak).
 */
import { appendFileSync } from 'node:fs';
import { join } from 'node:path';

import { ok, step, warn } from '../lib/log.ts';
import { resolveTarget } from './corpus.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { reportDir, Scratch, ulspBin } from './lib/paths.ts';
import { rssOf } from './lib/proc.ts';
import { percentile, QaError, slope } from './lib/stats.ts';
import { markdownTable, ms } from './lib/table.ts';
import { type Ctx, ulsp } from './lib/ulsp.ts';
import { languageOf, snapshotTree } from './lib/workspace.ts';
import { McpClient } from './mcp/client.ts';
import {
  argsFor,
  type Json,
  responseProblems,
  resultOf,
  toolResultProblems,
  toolsOf,
} from './mcp/shapes.ts';
import type { Check } from './smoke-checks.ts';

export const SOAK_BUDGET = {
  sampleEveryMs: 5000,
  /** Drift allowed after warm-up, MiB per minute. */
  rssSlopeMibPerMin: 1,
  /** The first share of samples is warm-up (caches filling), excluded from the slope. */
  warmupShare: 0.2,
  /** "`explore` end-to-end p99 ≤ 300 ms" — the slowest tool's budget bounds them all. */
  callP99Ms: 300,
  editEveryMs: 250,
  syncEveryMs: 5000,
} as const;

/** Deterministic PRNG (mulberry32): the same seed storms the same files. */
export function mulberry32(seed: number): () => number {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

export interface SoakMeasure {
  /** [minutes since start, RSS MiB] */
  rss: Array<[number, number]>;
  callMs: number[];
  protocolErrors: string[];
  syncProblems: string[];
  edits: number;
  syncs: number;
  exitedEarly: boolean;
}

export function soakChecks(m: SoakMeasure): Check[] {
  const steady = m.rss.slice(Math.floor(m.rss.length * SOAK_BUDGET.warmupShare));
  const drift = slope(steady);
  const p99 = m.callMs.length ? percentile(m.callMs, 99) : null;
  const add = (name: string, pass: boolean, detail: string): Check => ({
    name,
    verdict: pass ? 'pass' : 'fail',
    detail,
  });
  return [
    add('server alive for the whole run', !m.exitedEarly, m.exitedEarly ? 'exited early' : 'alive'),
    add(
      `RSS flat (slope ≤ ${SOAK_BUDGET.rssSlopeMibPerMin} MiB/min after warm-up)`,
      steady.length >= 2 && drift <= SOAK_BUDGET.rssSlopeMibPerMin,
      steady.length < 2
        ? `${steady.length} samples — run longer`
        : `${drift.toFixed(3)} MiB/min over ${steady.length} samples`,
    ),
    add(
      'zero protocol errors',
      m.protocolErrors.length === 0,
      m.protocolErrors.slice(0, 3).join('; ') || `${m.callMs.length} calls`,
    ),
    add(
      `tool-call p99 ≤ ${SOAK_BUDGET.callP99Ms} ms`,
      p99 !== null && p99 <= SOAK_BUDGET.callP99Ms,
      p99 === null ? 'no calls' : ms(p99),
    ),
    add(
      'every sync during the storm clean',
      m.syncProblems.length === 0,
      m.syncProblems.slice(0, 3).join('; ') || `${m.syncs} syncs, ${m.edits} edits`,
    ),
  ];
}

export async function soakMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--repo', '--clients']);
  const minutes = Number(p.positional[0] ?? '10');
  if (!(minutes > 0)) throw new QaError(`soak minutes must be > 0, got ${p.positional[0]}`);
  const clients = intFlag(p, '--clients', 3);
  const target = await resolveTarget(p.values['--repo'] ?? 'universal-lsp');
  using scratch = new Scratch(`soak-${target.name}`);
  const { root, files } = await snapshotTree(target.root, join(scratch.dir, 'tree'), target.subdir);
  const bin = ulspBin();
  const ctx: Ctx = {
    bin,
    root,
    cacheHome: scratch.cacheHome,
    scratch: scratch.dir,
    timeoutMs: 10 * 60_000,
  };
  step(`${target.name}: init`);
  const init = await ulsp(ctx, 'init');
  if (init.problem) throw new QaError(`soak needs an index: ${init.problem}`);

  const m: SoakMeasure = {
    rss: [],
    callMs: [],
    protocolErrors: [],
    syncProblems: [],
    edits: 0,
    syncs: 0,
    exitedEarly: false,
  };
  await using c = new McpClient([bin, 'serve', '--mcp', '--no-daemon'], root, {
    XDG_CACHE_HOME: scratch.cacheHome,
  });
  await c.request('initialize', {
    protocolVersion: '2025-06-18',
    capabilities: {},
    clientInfo: { name: 'qa-soak', version: '0' },
  });
  c.notify('notifications/initialized');
  const tools = toolsOf(resultOf((await c.request('tools/list')).msg)).filter(
    (t) => t.annotations.readOnlyHint === true,
  );
  if (!tools.length) throw new QaError('the server lists no read-only tools to call');
  const symbols = files
    .filter((f) => languageOf(f))
    .map((f) => f.replace(/^.*\//, '').replace(/\.[^.]+$/, ''));
  const argCtx = { symbols: symbols.slice(0, 50), files: files.slice(0, 50) };
  const sources = files.filter((f) => languageOf(f));

  const started = performance.now();
  const deadline = started + minutes * 60_000;
  const rand = mulberry32(0x5eed);
  step(
    `${target.name}: soaking ${minutes} min — ${clients} clients, ${tools.length} tools, ${sources.length} files to storm`,
  );

  const sampler = setInterval(() => {
    const kib = rssOf(c.pid);
    if (kib === null) m.exitedEarly = true;
    else m.rss.push([(performance.now() - started) / 60_000, kib / 1024]);
  }, SOAK_BUDGET.sampleEveryMs);
  const storm = setInterval(() => {
    const f = sources[Math.floor(rand() * sources.length)];
    if (!f) return;
    appendFileSync(join(root, f), '\n');
    m.edits++;
  }, SOAK_BUDGET.editEveryMs);

  const client = async (n: number) => {
    let i = n;
    while (performance.now() < deadline && !m.exitedEarly) {
      const t = tools[i++ % tools.length];
      if (!t) break;
      const r = await c.request(
        'tools/call',
        { name: t.name, arguments: argsFor(t.inputSchema, argCtx) as Json },
        30_000,
      );
      if (r.msg === null) {
        m.protocolErrors.push(`${t.name}: no response in 30 s`);
        continue;
      }
      m.callMs.push(r.ms);
      const problems = [...responseProblems(r.msg, r.id), ...toolResultProblems(resultOf(r.msg))];
      if (problems.length) m.protocolErrors.push(`${t.name}: ${problems.join(', ')}`);
    }
  };
  const syncer = async () => {
    while (performance.now() + SOAK_BUDGET.syncEveryMs < deadline) {
      await Bun.sleep(SOAK_BUDGET.syncEveryMs);
      const s = await ulsp(ctx, 'sync');
      m.syncs++;
      if (s.problem) m.syncProblems.push(s.problem);
    }
  };
  await Promise.all([...Array.from({ length: clients }, (_, n) => client(n)), syncer()]);
  clearInterval(sampler);
  clearInterval(storm);
  if (c.unparsable.length) m.protocolErrors.push(`${c.unparsable.length} non-JSON stdout lines`);

  const checks = soakChecks(m);
  const out = reportDir(new Date());
  await Bun.write(
    join(out, `soak-${target.name}.json`),
    `${JSON.stringify({ repo: target.name, minutes, clients, checks, ...m }, null, 2)}\n`,
  );
  const p50 = m.callMs.length ? percentile(m.callMs, 50) : null;
  console.log(
    `\n**soak — ${target.name}** (${minutes} min, ${clients} clients, ${m.callMs.length} calls, p50 ${ms(p50)}, ${m.edits} edits, ${m.syncs} syncs)\n`,
  );
  console.log(
    markdownTable(
      ['check', 'verdict', 'detail'],
      checks.map((x) => [x.name, x.verdict, x.detail]),
    ),
  );
  const failed = checks.filter((x) => x.verdict === 'fail').length;
  if (failed) warn(`${failed} soak checks failed — JSON in ${out}`);
  else ok(`soak clean — JSON in ${out}`);
  return failed ? 1 : 0;
}

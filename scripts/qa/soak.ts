/**
 * `bin/qa soak [minutes] [--repo name] [--clients N]` — one runner-mode MCP process
 * under concurrent scripted clients while an edit storm rewrites a scratch copy and
 * `ulsp sync` integrates it (the out-of-editor path, docs/engine/filesystem-changes.md).
 * Memory is sampled every 5 s, once the resting level has settled. Passes when it did
 * settle and stays flat, nothing broke the protocol, and the tool-call p99 is within
 * budget (plan 101 slice 22 §Soak).
 */
import { appendFileSync, statSync } from 'node:fs';
import { availableParallelism, loadavg } from 'node:os';
import { join } from 'node:path';

import { ok, step, warn } from '../lib/log.ts';
import { resolveTarget } from './corpus.ts';
import { intFlag, minutesArg, parseArgs } from './lib/args.ts';
import { checkpointAfter } from './lib/checkpoint.ts';
import { type LiveHeap, liveHeapOf, type NoReading } from './lib/live-heap.ts';
import { reportDir, Scratch, ulspBin } from './lib/paths.ts';
import { memoryOf } from './lib/proc.ts';
import { askedOften, questionsOf } from './lib/questions.ts';
import { floors, percentile, QaError, slope } from './lib/stats.ts';
import { markdownTable, ms } from './lib/table.ts';
import { type Ctx, ulsp } from './lib/ulsp.ts';
import { languageOf, snapshotTree } from './lib/workspace.ts';
import { McpClient } from './mcp/client.ts';
import {
  type Json,
  responseProblems,
  resultOf,
  textOf,
  toolResultProblems,
  toolsOf,
} from './mcp/shapes.ts';
import type { Check } from './smoke-checks.ts';

export const SOAK_BUDGET = {
  sampleEveryMs: 5000,
  /** Drift of the anonymous RSS floor allowed after warm-up, MiB per minute. */
  rssSlopeMibPerMin: 1,
  /**
   * The floor is the lowest anonymous-RSS sample of each window this long. An edit
   * storm keeps transients in flight (a snapshot's search index, an integration)
   * that come and go between samples; the resting level under them is what a
   * long-lived process keeps, and what a leak raises.
   */
  floorWindowMin: 0.5,
  /** The first share of samples is warm-up (caches filling), excluded from the slope. */
  warmupShare: 0.2,
  /** "`explore` end-to-end p99 ≤ 300 ms" — the slowest tool's budget bounds them all. */
  callP99Ms: 300,
  editEveryMs: 250,
  /** Files of one warm-up save: few enough that a request integrates them, as in the storm. */
  warmupBatch: 8,
  /** Passes over every file before a level that still rises is called a leak. */
  warmupPasses: 6,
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
  /** [minutes since start, VmRSS MiB]: reported, not gated (it counts clean file pages). */
  rss: Array<[number, number]>;
  /** [minutes since start, RssAnon MiB]: the heap and stacks, gated by its floor. */
  anon: Array<[number, number]>;
  /** What each call took, by the tool that was asked and the name it was asked about. */
  callMs: Record<string, number[]>;
  /** The resting RssAnon, MiB, before the first warm-up pass and after each. */
  warmup: number[];
  /** How many files a warm-up pass saves. */
  passFiles: number;
  /** The heap as the storm begins and after it, settled. */
  heapBefore: LiveHeap | NoReading;
  heapAfter: LiveHeap | NoReading;
  protocolErrors: string[];
  syncProblems: string[];
  edits: number;
  syncs: number;
  exitedEarly: boolean;
  /** The run's length: the sampler may tick once more while a call finishes. */
  minutes: number;
  /** The host's 1-minute load average when the run ended: what the p99 is read beside. */
  hostLoad: number;
}

/**
 * What a warm-up pass may add to the resting level, MiB: the slope the run is held to,
 * over the time the storm takes for as many edits. A leak per edit that the gate would
 * catch in the run never gets under it.
 */
export function passBudgetMib(files: number): number {
  return (SOAK_BUDGET.rssSlopeMibPerMin * files * SOAK_BUDGET.editEveryMs) / 60_000;
}

/** The last pass raised the resting level by no more than its budget. */
export function levelSettled(levels: number[], files: number): boolean {
  const [before, after] = levels.slice(-2);
  return before !== undefined && after !== undefined && after - before <= passBudgetMib(files);
}

/**
 * RSS moves with what the allocator does about freed pages (holes, a purge delay); the
 * bytes of the blocks in use do not. Held to the same limit, over the whole run.
 */
function liveHeapCheck(m: SoakMeasure): Check {
  const name = `live heap flat (≤ ${SOAK_BUDGET.rssSlopeMibPerMin} MiB/min over the run)`;
  if ('why' in m.heapBefore || 'why' in m.heapAfter) {
    const unread = [m.heapBefore, m.heapAfter].filter((heap): heap is NoReading => 'why' in heap);
    const none = unread.find(({ broken }) => broken) ?? (unread[0] as NoReading);
    // A check that cannot see is no check: where all is there that it needs, it has to work.
    return { name, verdict: none.broken ? 'fail' : 'gap', detail: `not readable: ${none.why}` };
  }
  const grown = m.heapAfter.usedMib - m.heapBefore.usedMib;
  const text = (h: LiveHeap) =>
    `${h.usedMib.toFixed(1)} in ${h.areaMib.toFixed(0)} MiB of pages (${h.waitingMib.toFixed(0)} ` +
    `freed and not taken back, ${h.leftMib.toFixed(0)} of ended threads)`;
  return {
    name,
    verdict: grown <= SOAK_BUDGET.rssSlopeMibPerMin * m.minutes ? 'pass' : 'fail',
    detail: `${text(m.heapBefore)} → ${text(m.heapAfter)}`,
  };
}

export interface ToolRow {
  tool: string;
  calls: number;
  p50: number;
  p99: number;
  max: number;
  /** Calls over the p99 budget: whose they are is who makes the tail. */
  over: number;
}

/** One row per tool, the most calls over the budget first, then the slowest. */
export function toolRows(callMs: SoakMeasure['callMs']): ToolRow[] {
  return Object.entries(callMs)
    .map(([tool, took]) => ({
      tool,
      calls: took.length,
      p50: percentile(took, 50),
      p99: percentile(took, 99),
      max: percentile(took, 100),
      over: took.filter((t) => t > SOAK_BUDGET.callP99Ms).length,
    }))
    .sort((a, b) => b.over - a.over || b.p99 - a.p99);
}

export function soakChecks(m: SoakMeasure): Check[] {
  // Samples the sampler took after the deadline, while a call finished, are not the run.
  const run = m.anon.filter(([t]) => t <= m.minutes);
  const steady = run.slice(Math.floor(run.length * SOAK_BUDGET.warmupShare));
  const floor = floors(steady, SOAK_BUDGET.floorWindowMin, steady[0]?.[0] ?? 0, m.minutes);
  const drift = slope(floor);
  const callMs = Object.values(m.callMs).flat();
  const p99 = callMs.length ? percentile(callMs, 99) : null;
  const [slowest] = toolRows(m.callMs);
  const add = (name: string, pass: boolean, detail: string): Check => ({
    name,
    verdict: pass ? 'pass' : 'fail',
    detail,
  });
  return [
    add('server alive for the whole run', !m.exitedEarly, m.exitedEarly ? 'exited early' : 'alive'),
    add(
      `resting level settled within ${SOAK_BUDGET.warmupPasses} passes over every file`,
      levelSettled(m.warmup, m.passFiles),
      `${m.warmup.map((l) => l.toFixed(0)).join(' → ')} MiB, a pass may add ${passBudgetMib(m.passFiles).toFixed(1)}`,
    ),
    add(
      `anon RSS floor flat (slope ≤ ${SOAK_BUDGET.rssSlopeMibPerMin} MiB/min after warm-up)`,
      floor.length >= 2 && drift <= SOAK_BUDGET.rssSlopeMibPerMin,
      floor.length < 2
        ? `${floor.length} floor windows — run longer`
        : `${drift.toFixed(3)} MiB/min over ${floor.length} floors of ${steady.length} samples` +
            ` (all-samples VmRSS ${slope(m.rss.slice(Math.floor(m.rss.length * SOAK_BUDGET.warmupShare))).toFixed(3)} MiB/min)`,
    ),
    liveHeapCheck(m),
    add(
      'zero protocol errors',
      m.protocolErrors.length === 0,
      m.protocolErrors.slice(0, 3).join('; ') || `${callMs.length} calls`,
    ),
    add(
      `tool-call p99 ≤ ${SOAK_BUDGET.callP99Ms} ms`,
      p99 !== null && p99 <= SOAK_BUDGET.callP99Ms,
      p99 === null
        ? 'no calls'
        : `${ms(p99)}, most by ${slowest?.tool} (p99 ${ms(slowest?.p99 ?? null)}), host load ${m.hostLoad.toFixed(0)} on ${availableParallelism()} cores`,
    ),
    add(
      'every sync during the storm clean',
      m.syncProblems.length === 0,
      m.syncProblems.slice(0, 3).join('; ') || `${m.syncs} syncs, ${m.edits} edits`,
    ),
  ];
}

/**
 * One warm-up `settle` reply: "ok" when integrated, "partial" when still working; a
 * QaError for anything else — a JSON-RPC error, a malformed result, a tool error.
 */
export function settleVerdict(msg: unknown, id: Json): 'ok' | 'partial' {
  const result = resultOf(msg);
  const problems = [...responseProblems(msg, id), ...toolResultProblems(result)];
  if (problems.length || result === null) {
    throw new QaError(`settle: ${problems.join(', ')}`);
  }
  const text = textOf(result);
  if (result.isError === true) throw new QaError(`settle failed: ${text}`);
  if (/^status: ok$/m.test(text)) return 'ok';
  if (/^status: partial$/m.test(text)) return 'partial';
  throw new QaError(`settle: neither ok nor partial: ${text.slice(0, 200)}`);
}

/** `settle` until nothing is pending; a QaError when it never gets there. */
export async function settleAll(c: McpClient): Promise<void> {
  const attempts = 60; // × 8 s: a cold re-integration of a large repository fits
  for (let i = 0; i < attempts; i++) {
    const r = await c.request(
      'tools/call',
      { name: 'settle', arguments: { timeout_ms: 8000 } },
      30_000,
    );
    if (r.msg === null) throw new QaError('settle: no response in 30 s');
    if (settleVerdict(r.msg, r.id) === 'ok') return;
  }
  throw new QaError(`settle: still integrating after ${attempts} settles`);
}

/** `items` in a random order. */
function shuffled<T>(items: T[], rand: () => number): T[] {
  return items
    .map((item) => ({ item, at: rand() }))
    .sort((a, b) => a.at - b.at)
    .map(({ item }) => item);
}

/** The lowest of a few readings: the level under what the last call left in flight. */
async function restingMib(pid: number): Promise<number> {
  let lowest = Number.POSITIVE_INFINITY;
  for (let i = 0; i < 10; i++) {
    await Bun.sleep(300);
    const mem = memoryOf(pid);
    if (mem === null) throw new QaError('warm-up: the server exited');
    lowest = Math.min(lowest, mem.anonKib / 1024);
  }
  return lowest;
}

/**
 * Warm-up by state, not by clock. Two one-time costs are bounded by the index and would
 * read as drift for the first 20 minutes, while random edits reach the last files:
 * - the first write to a file moves it from the loaded checkpoint into live,
 *   re-extracted state. Every file is written once, in one go.
 * - that bulk extraction leaves the facts of all files packed in the pages of a few
 *   threads, and saves replace them one by one: until most files were saved again,
 *   nearly every such page still has something live in it and stays, half empty.
 * So passes of small saves over every file follow, until one leaves the level where it was.
 * Returns the level before the first and after each.
 */
async function warmUp(c: McpClient, root: string, sources: string[]): Promise<number[]> {
  const rand = mulberry32(0xa11);
  for (const f of sources) appendFileSync(join(root, f), '\n');
  await settleAll(c);
  const levels = [await restingMib(c.pid)];
  while (levels.length <= SOAK_BUDGET.warmupPasses && !levelSettled(levels, sources.length)) {
    const order = shuffled(sources, rand);
    for (let i = 0; i < order.length; i += SOAK_BUDGET.warmupBatch) {
      for (const f of order.slice(i, i + SOAK_BUDGET.warmupBatch)) {
        appendFileSync(join(root, f), '\n');
      }
      await settleAll(c);
    }
    levels.push(await restingMib(c.pid));
  }
  return levels;
}

export async function soakMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--repo', '--clients']);
  const minutes = minutesArg(p, 'soak', 10);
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
    anon: [],
    callMs: {},
    warmup: [],
    passFiles: 0,
    heapBefore: { why: 'the run ended before', broken: false },
    heapAfter: { why: 'the run ended before', broken: false },
    protocolErrors: [],
    syncProblems: [],
    edits: 0,
    syncs: 0,
    exitedEarly: false,
    minutes,
    hostLoad: 0,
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

  step(`${target.name}: warm-up — ${sources.length} files saved until the memory settles`);
  m.passFiles = sources.length;
  m.warmup = await warmUp(c, root, sources);
  const questions = questionsOf(tools, [
    argCtx,
    await askedOften(c, argCtx, root, sources, symbols),
  ]);
  for (const q of questions) {
    // what a first answer makes, as the search index, stays
    await c.request('tools/call', { name: q.tool, arguments: q.args }, 30_000);
  }
  step(`${target.name}: heap at rest, after the next checkpoint`);
  const restingHeap = async () => {
    await settleAll(c);
    const lastSave = Math.max(...sources.map((f) => statSync(join(root, f)).mtimeMs));
    await checkpointAfter(scratch.cacheHome, lastSave);
    await Bun.sleep(1000); // what it was written from is freed
    return liveHeapOf(c.pid);
  };
  m.heapBefore = await restingHeap();

  const started = performance.now();
  const deadline = started + minutes * 60_000;
  const rand = mulberry32(0x5eed);
  step(
    `${target.name}: soaking ${minutes} min — ${clients} clients, ${tools.length} tools, ${sources.length} files to storm`,
  );

  const sampler = setInterval(() => {
    const mem = memoryOf(c.pid);
    if (mem === null) {
      m.exitedEarly = true;
      return;
    }
    const at = (performance.now() - started) / 60_000;
    m.rss.push([at, mem.rssKib / 1024]);
    m.anon.push([at, mem.anonKib / 1024]);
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
      const q = questions[i++ % questions.length];
      if (!q) break;
      const r = await c.request('tools/call', { name: q.tool, arguments: q.args }, 30_000);
      if (r.msg === null) {
        m.protocolErrors.push(`${q.label}: no response in 30 s`);
        continue;
      }
      const took = m.callMs[q.label];
      if (took) took.push(r.ms);
      else m.callMs[q.label] = [r.ms];
      const problems = [...responseProblems(r.msg, r.id), ...toolResultProblems(resultOf(r.msg))];
      if (problems.length) m.protocolErrors.push(`${q.label}: ${problems.join(', ')}`);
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
  m.hostLoad = loadavg()[0] ?? 0;
  if (!m.exitedEarly) {
    m.heapAfter = await restingHeap();
  }
  if (c.unparsable.length) m.protocolErrors.push(`${c.unparsable.length} non-JSON stdout lines`);

  const checks = soakChecks(m);
  const out = reportDir(new Date());
  await Bun.write(
    join(out, `soak-${target.name}.json`),
    `${JSON.stringify({ repo: target.name, minutes, clients, checks, ...m }, null, 2)}\n`,
  );
  const callMs = Object.values(m.callMs).flat();
  const p50 = callMs.length ? percentile(callMs, 50) : null;
  console.log(
    `\n**soak — ${target.name}** (${minutes} min, ${clients} clients, ${callMs.length} calls, p50 ${ms(p50)}, ${m.edits} edits, ${m.syncs} syncs)\n`,
  );
  console.log(
    markdownTable(
      ['check', 'verdict', 'detail'],
      checks.map((x) => [x.name, x.verdict, x.detail]),
    ),
  );
  console.log(
    `\n${markdownTable(
      ['tool', 'calls', 'p50', 'p99', 'max', `over ${SOAK_BUDGET.callP99Ms} ms`],
      toolRows(m.callMs).map((r) => [
        r.tool,
        String(r.calls),
        ms(r.p50),
        ms(r.p99),
        ms(r.max),
        String(r.over),
      ]),
    )}`,
  );
  const failed = checks.filter((x) => x.verdict === 'fail').length;
  if (failed) warn(`${failed} soak checks failed — JSON in ${out}`);
  else ok(`soak clean — JSON in ${out}`);
  return failed ? 1 : 0;
}

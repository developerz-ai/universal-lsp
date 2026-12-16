/**
 * `bin/qa soak 60 --load`: ten workspaces, ten agents, an hour, and three real
 * disruptions (kill mid-session, upgrade with live sessions, inotify exhaustion).
 * Per-workspace p50/p99 and RSS-over-time are reported with the harness SHA.
 * A dev QA command, never a gate. Missing capability fails the run, not `gap`.
 */
import { appendFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { step, warn } from '../lib/log.ts';
import { resolveTarget } from './corpus.ts';
import { loadManifest } from './corpus-manifest.ts';
import { intFlag, type Parsed } from './lib/args.ts';
import { reportDir, Scratch, ulspBin } from './lib/paths.ts';
import { memoryOf } from './lib/proc.ts';
import { floors, percentile, QaError, slope } from './lib/stats.ts';
import { markdownTable, ms } from './lib/table.ts';
import { type Ctx, ulsp } from './lib/ulsp.ts';
import { languageOf, snapshotTree } from './lib/workspace.ts';
import type { McpClient } from './mcp/client.ts';
import {
  argsFor,
  type Json,
  responseProblems,
  resultOf,
  type ToolDef,
  textOf,
  toolResultProblems,
  toolsOf,
} from './mcp/shapes.ts';
import type { Check } from './smoke-checks.ts';
import { mulberry32, SOAK_BUDGET } from './soak.ts';
import { type LoadWorkspace, openSession, runScenario } from './soak-load-scenarios.ts';

/** Ten repos, ten agents, an hour: the ADR 0020 acceptance workload. */
export const LOAD = { minutes: 60, repos: 10, agents: 10 } as const;

/** What each disruption needs to do while the load is running. */
export const SCENARIOS = ['kill-mid-session', 'live-upgrade', 'watch-exhaustion'] as const;

export type ScenarioName = (typeof SCENARIOS)[number];

export interface Workload {
  /** Round-trip milliseconds of each read-only tool call. */
  calls: number[];
  /** [minutes since start, VmRSS MiB]: reported, not gated (includes clean file pages). */
  rss: Array<[number, number]>;
  /** [minutes since start, RssAnon MiB]: the heap floor, gated for drift. */
  anon: Array<[number, number]>;
  edits: number;
  /** How many agents used this workspace; must be > 0 for a workspace in the report. */
  agents: number;
  /** Tap for a scenario to prove the workspace was live at that moment. */
  lastCallMs: number | null;
}

export interface LoadResult {
  startedAt: string;
  commitSha: string;
  binarySha256: string;
  repos: number;
  agents: number;
  minutes: number;
  quietMs: number;
  maxWaitMs: number;
  workspaces: Record<string, Workload>;
  scenarios: Array<{
    name: ScenarioName;
    workspace: string;
    minute: number;
    ok: boolean;
    detail: string;
  }>;
  errors: string[];
}

/** Verdicts on a recorded run: scale, per-workspace latency/RSS, scenarios, errors. */
export function loadChecks(r: LoadResult): Check[] {
  const add = (name: string, pass: boolean, detail: string): Check => ({
    name,
    verdict: pass ? 'pass' : 'fail',
    detail,
  });
  const checks: Check[] = [];
  for (const name of SCENARIOS) {
    const s = r.scenarios.find((x) => x.name === name);
    checks.push(add(name, s?.ok === true, s?.detail ?? 'not exercised'));
  }
  for (const [name, w] of Object.entries(r.workspaces)) {
    const p50 = w.calls.length ? percentile(w.calls, 50) : null;
    const p99 = w.calls.length ? percentile(w.calls, 99) : null;
    checks.push(
      add(
        `${name} p50/p99`,
        w.agents > 0 && w.calls.length > 0 && p99 !== null && p99 <= SOAK_BUDGET.callP99Ms,
        `${w.agents} agents, ${w.calls.length} calls, p50 ${ms(p50)}, p99 ${ms(p99)}`,
      ),
    );
    // Same floor rule as the soak: at most 1 MiB/min of anonymous RSS after warm-up.
    const floor = floors(w.anon, SOAK_BUDGET.floorWindowMin, 0, r.minutes);
    checks.push(
      add(
        `${name} RSS over time`,
        w.rss.length >= 2 && floor.length >= 2 && slope(floor) <= SOAK_BUDGET.rssSlopeMibPerMin,
        `${w.rss.length} samples over ${r.minutes.toFixed(1)} min, anon floor ${slope(floor).toFixed(3)} MiB/min`,
      ),
    );
  }
  checks.push(
    add('zero protocol errors', r.errors.length === 0, r.errors.slice(0, 3).join('; ') || 'none'),
  );
  checks.push(
    add(
      'acceptance scale',
      r.repos >= LOAD.repos && r.agents >= LOAD.agents && r.minutes >= LOAD.minutes,
      `${r.repos} repos, ${r.agents} agents, ${r.minutes.toFixed(1)} min`,
    ),
  );
  return checks;
}

/** Markdown summary for the recorded series; the full samples live in the JSON. */
export function loadReport(r: LoadResult, checks: readonly Check[]): string {
  const rows = Object.entries(r.workspaces).map(([name, w]) => [
    name,
    String(w.agents),
    String(w.calls.length),
    w.calls.length ? ms(percentile(w.calls, 50)) : '—',
    w.calls.length ? ms(percentile(w.calls, 99)) : '—',
    `${Math.min(...w.rss.map((s) => s[1])).toFixed(0)}..${Math.max(...w.rss.map((s) => s[1])).toFixed(0)}`,
  ]);
  return [
    `# soak load test — ${r.startedAt}`,
    `- ${r.repos} repos, ${r.agents} agents, ${r.minutes.toFixed(2)} min, harness SHA ${r.commitSha.slice(0, 12)}`,
    `- binary ${r.binarySha256.slice(0, 12)}, watch quiet ${r.quietMs} ms / max_wait ${r.maxWaitMs} ms`,
    markdownTable(['workspace', 'agents', 'calls', 'p50', 'p99', 'RSS MiB'], rows),
    '## scenarios',
    ...r.scenarios.map(
      (s) => `- ${s.name} on ${s.workspace} at ${s.minute.toFixed(1)} min: ${s.detail}`,
    ),
    '## verdicts',
    ...checks.map((c) => `- ${c.verdict}: ${c.name} — ${c.detail}`),
  ].join('\n');
}

async function sha256(path: string): Promise<string> {
  const h = new Bun.CryptoHasher('sha256');
  h.update(await Bun.file(path).arrayBuffer());
  return h.digest('hex');
}

/** An MCP attempt over a live workspace, checking both the frame and the tool result. */
async function callTool(c: McpClient, t: ToolDef, args: Json): Promise<string> {
  const reply = await c.request('tools/call', { name: t.name, arguments: args }, 30_000);
  if (reply.msg === null) throw new QaError(`${t.name}: no response in 30 s`);
  const problems = [
    ...responseProblems(reply.msg, reply.id),
    ...toolResultProblems(resultOf(reply.msg)),
  ];
  if (problems.length) throw new QaError(`${t.name}: ${problems.join(', ')}`);
  const result = resultOf(reply.msg);
  if (result?.isError === true) throw new QaError(`${t.name}: ${textOf(result).slice(0, 160)}`);
  return textOf(result);
}

type Workspace = LoadWorkspace & {
  files: string[];
  symbols: string[];
  sample: Workload;
};

/** Drive one agent for `minutes`: read-only tool mix, edits, and periodic samples. */
async function agent(
  w: Workspace,
  seed: number,
  deadline: number,
  started: number,
  r: LoadResult,
): Promise<void> {
  const rand = mulberry32(seed);
  w.sample.agents++;
  let i = seed;
  while (performance.now() < deadline) {
    const t = w.tools[i++ % w.tools.length];
    if (!t || !w.files.length) return;
    const args = argsFor(t.inputSchema, { symbols: w.symbols, files: w.files });
    let failed = false;
    // Latency is the tool call alone. Memory sampling in the same elapsed time would
    // fold an unrelated tool's duration into this workspace's round trip.
    const before = performance.now();
    try {
      await callTool(w.client, t, args as Json);
    } catch (e) {
      r.errors.push(`${w.name}: ${String(e)}`);
      failed = true;
    }
    const roundTrip = performance.now() - before;
    w.sample.lastCallMs = roundTrip;
    if (!failed) w.sample.calls.push(roundTrip);

    if (rand() < 0.1) {
      const file = w.files[Math.floor(rand() * w.files.length)];
      if (file) {
        appendFileSync(join(w.ctx.root, file), '\n');
        w.sample.edits++;
      }
    }
    const mem = memoryOf(w.client.pid);
    if (mem === null) {
      r.errors.push(`${w.name}: server process exited`);
      return;
    }
    const at = (performance.now() - started) / 60_000;
    w.sample.rss.push([at, mem.rssKib / 1024]);
    w.sample.anon.push([at, mem.anonKib / 1024]);
    // Spread samples over the whole run rather than busy-looping on a fast tool.
    await Bun.sleep(SOAK_BUDGET.editEveryMs);
  }
}

/** The workspace a scenario uses: one that has answered a call this tick. */
function live(windows: Workspace[], index: number): Workspace | undefined {
  return (
    windows.filter((w) => w.sample.lastCallMs !== null)[index] ??
    windows[index % Math.max(1, windows.length)]
  );
}

async function runLoad(args: LoadArgsRequired): Promise<number> {
  const bin = ulspBin();
  using scratch = new Scratch('soak-load');
  const r: LoadResult = {
    startedAt: new Date().toISOString(),
    commitSha: (await run(['git', '-C', REPO_ROOT, 'rev-parse', 'HEAD'])).stdout.trim(),
    binarySha256: await sha256(bin),
    repos: args.repos.length,
    agents: args.agents,
    minutes: 0,
    quietMs: args.quietMs,
    maxWaitMs: args.maxWaitMs,
    workspaces: {},
    scenarios: [],
    errors: [],
  };
  const windows: Workspace[] = [];
  const started = performance.now();
  const deadline = started + args.minutes * 60_000;
  try {
    for (const name of args.repos) {
      const target = await resolveTarget(name);
      const { root, files } = await snapshotTree(
        target.root,
        join(scratch.dir, target.name),
        target.subdir,
      );
      const ctx: Ctx = {
        bin,
        root,
        cacheHome: scratch.cacheHome,
        scratch: scratch.dir,
        timeoutMs: 10 * 60_000,
      };
      step(`${target.name}: load init`);
      const init = await ulsp(ctx, 'init');
      if (init.problem) throw new QaError(`${target.name}: load init: ${init.problem}`);
      const client = await openSession(bin, { ctx } as Workspace);
      const tools = toolsOf(resultOf((await client.request('tools/list')).msg)).filter(
        (t) => t.annotations.readOnlyHint === true,
      );
      if (!tools.length) throw new QaError(`${target.name}: no read-only tools to call`);
      const sources = files.filter((f) => languageOf(f));
      const sample: Workload = {
        calls: [],
        rss: [],
        anon: [],
        edits: 0,
        agents: 0,
        lastCallMs: null,
      };
      r.workspaces[target.name] = sample;
      windows.push({
        name: target.name,
        client,
        ctx,
        tools,
        files: sources,
        symbols: sources.slice(0, 50).map((f) => f.replace(/^.*\//, '').replace(/\.[^.]+$/, '')),
        sample,
      });
    }
    step(
      `load: ${windows.length} repos, ${args.agents} agents, ${args.minutes} min, ` +
        `${windows.reduce((n, w) => n + w.tools.length, 0)} read-only tools`,
    );

    // Every agent uses every workspace: ten agents means ten concurrent clients per
    // repo, not one client per repo with an unenforced `--clients` number in the JSON.
    const runners = windows.flatMap((w, i) =>
      Array.from({ length: args.agents }, (_, a) =>
        agent(w, 0x10ad + i * args.agents + a, deadline, started, r),
      ),
    );
    while (performance.now() < deadline) {
      r.minutes = (performance.now() - started) / 60_000;

      // A client dying mid-session must leave the others working. Kill one of the
      // agent clients' shared server, then open a replacement on the same workspace;
      // the surviving agents keep using the old handle until their next call fails,
      // so the scenario asserts the replacement can answer from the same index.
      if (
        r.minutes >= args.minutes / 2 &&
        !r.scenarios.some((x) => x.name === 'kill-mid-session')
      ) {
        const w = live(windows, 0);
        if (w)
          await runScenario(r, 'kill-mid-session', w, {
            bin,
            scratch,
            agents: args.agents,
            call: callTool,
          });
      }

      // Live upgrade: rebuild the engine under the running sessions, scan the
      // scratch cache with `doctor`, then start a new session on that same cache.
      // `doctor` is the registered verb (there is no `update --check`).
      if (
        r.minutes >= (args.minutes * 7) / 10 &&
        !r.scenarios.some((x) => x.name === 'live-upgrade')
      ) {
        const w = live(windows, 1);
        if (w)
          await runScenario(r, 'live-upgrade', w, {
            bin,
            scratch,
            agents: args.agents,
            call: callTool,
          });
      }

      // Exhaust inotify's per-user watch budget with real watches, then prove the
      // daemon still serves. Held watches are always released, even on failure.
      if (
        r.minutes >= (args.minutes * 9) / 10 &&
        !r.scenarios.some((x) => x.name === 'watch-exhaustion')
      ) {
        const w = live(windows, 2);
        if (w)
          await runScenario(r, 'watch-exhaustion', w, {
            bin,
            scratch,
            agents: args.agents,
            call: callTool,
          });
      }

      await Bun.sleep(SOAK_BUDGET.sampleEveryMs);
    }
    await Promise.all(runners);
  } finally {
    for (const w of windows) await w.client[Symbol.asyncDispose]();
  }
  r.minutes = (performance.now() - started) / 60_000;
  const checks = loadChecks(r);
  const dir = reportDir(new Date());
  await Bun.write(join(dir, 'soak-load.json'), `${JSON.stringify(r, null, 2)}\n`);
  await Bun.write(join(dir, 'soak-load.md'), loadReport(r, checks));
  const failed = checks.filter((c) => c.verdict === 'fail').length;
  warn(`${failed} load checks failed — report in ${dir}`);
  return failed ? 1 : 0;
}

type LoadArgsRequired = {
  minutes: number;
  repos: string[];
  agents: number;
  quietMs: number;
  maxWaitMs: number;
};

/** `bin/qa soak 60 --load`: ten repos, ten agents, an hour by default. Flags allow a
 * short CI smoke (`bin/qa soak 0.1 --load --repos 2 --agents 1`). */
export async function soakLoadMain(flags: Parsed, minutes: number): Promise<number> {
  const names: string[] = [];
  const named = flags.values['--repo'];
  if (named) names.push(...named.split(',').filter(Boolean));
  const count = intFlag(flags, '--repos', LOAD.repos);
  const manifest = await loadManifest();
  for (const m of manifest.repos) {
    if (names.length >= count) break;
    if (!names.includes(m.name)) names.push(m.name);
  }
  if (names.length < count)
    throw new QaError(`only ${names.length} corpus repos available; need ${count}`);
  if (!(minutes > 0)) throw new QaError(`soak minutes must be > 0, got ${minutes}`);
  return runLoad({
    minutes,
    agents: intFlag(flags, '--agents', intFlag(flags, '--clients', LOAD.agents)),
    repos: names.slice(0, count),
    quietMs: intFlag(flags, '--quiet-ms', 2500),
    maxWaitMs: intFlag(flags, '--max-wait-ms', 10_000),
  });
}

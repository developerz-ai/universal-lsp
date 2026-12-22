/**
 * `bin/qa mcp [repo]` — a scripted MCP stdio session against `ulsp serve --mcp
 * --no-daemon` on a scratch copy of `repo` (default: this repository). Checks the
 * lifecycle, every tool with representative and bad arguments, cancellation, the
 * missing-index contract and exit-on-EOF (docs/engine/mcp.md, dz contract #1/#3/#8).
 */
import { mkdirSync } from 'node:fs';
import { join } from 'node:path';

import { ok, step, warn } from '../lib/log.ts';
import { resolveTarget, type Target } from './corpus.ts';
import { reportDir, Scratch, ulspBin } from './lib/paths.ts';
import { sampleSymbols } from './lib/sample.ts';
import { median, percentile } from './lib/stats.ts';
import { markdownTable, ms } from './lib/table.ts';
import { type Ctx, ulsp } from './lib/ulsp.ts';
import { snapshotTree } from './lib/workspace.ts';
import { McpClient } from './mcp/client.ts';
import { exploreProblems } from './mcp/explore-format.ts';
import {
  type ArgContext,
  argsFor,
  badArgsFor,
  errorCode,
  type Json,
  refused,
  responseProblems,
  resultOf,
  type ToolDef,
  textOf,
  toolResultProblems,
  toolsListProblems,
  toolsOf,
} from './mcp/shapes.ts';
import type { Check } from './smoke-checks.ts';

/** dz contract #8: the runner exits on EOF; budget from the QA plan. */
const EOF_EXIT_MS = 100;
/** How long a late exit is waited for, to report how late it was. */
const EOF_GIVE_UP_MS = 2_000;
const PROTOCOL = '2025-06-18';
const INIT_PARAMS: Json = {
  protocolVersion: PROTOCOL,
  capabilities: {},
  clientInfo: { name: 'ulsp-qa', version: '0' },
};

export interface McpReport {
  repo: string;
  tools: string[];
  checks: Check[];
  latency: Array<{ tool: string; ms: number; isError: boolean | null }>;
}

class Checks {
  readonly list: Check[] = [];
  add(name: string, ok: boolean, detail: string) {
    this.list.push({ name, verdict: ok ? 'pass' : 'fail', detail });
  }
  gap(name: string, detail: string) {
    this.list.push({ name, verdict: 'gap', detail });
  }
}

const serveArgv = (bin: string) => [bin, 'serve', '--mcp', '--no-daemon'];

async function lifecycle(c: McpClient, checks: Checks): Promise<void> {
  const early = await c.request('tools/list');
  checks.add(
    'request before initialize → -32600',
    errorCode(early.msg) === -32600,
    `got ${JSON.stringify(early.msg).slice(0, 160)}`,
  );
  const ping = await c.request('ping');
  checks.add(
    'ping before initialize → {}',
    JSON.stringify(resultOf(ping.msg)) === '{}',
    `${Math.round(ping.ms)} ms`,
  );
  const init = await c.request('initialize', INIT_PARAMS);
  const r = resultOf(init.msg);
  const problems = responseProblems(init.msg, init.id);
  if (!r) problems.push('no result');
  else {
    if (r.protocolVersion !== PROTOCOL)
      problems.push(`protocolVersion ${JSON.stringify(r.protocolVersion)}`);
    if (JSON.stringify(r.serverInfo).indexOf('"name":"ulsp"') < 0)
      problems.push('serverInfo.name is not ulsp');
    if (typeof r.instructions === 'string' && r.instructions.length > 1024)
      problems.push('instructions > 1 KiB');
  }
  checks.add(
    'initialize answers the client version',
    problems.length === 0,
    problems.join('; ') || `${Math.round(init.ms)} ms`,
  );
  c.notify('notifications/initialized');
  const again = await c.request('initialize', INIT_PARAMS);
  checks.add(
    'second initialize → -32600',
    errorCode(again.msg) === -32600,
    `code ${errorCode(again.msg)}`,
  );
  const unknown = await c.request('qa/no-such-method');
  checks.add(
    'unknown method → -32601',
    errorCode(unknown.msg) === -32601,
    `code ${errorCode(unknown.msg)}`,
  );
  const before = c.received.length;
  c.sendRaw('{"jsonrpc":"2.0","id":');
  const pingAfter = await c.request('ping');
  const parseErr = c.received.slice(before).find((x) => errorCode(x.msg) === -32700);
  checks.add(
    'malformed line → -32700, session survives',
    parseErr !== undefined && resultOf(pingAfter.msg) !== null,
    parseErr ? 'parse error answered' : 'no -32700 response to a truncated line',
  );
}

async function exerciseTools(
  c: McpClient,
  checks: Checks,
  argCtx: ArgContext,
  report: McpReport,
): Promise<ToolDef[]> {
  const list = await c.request('tools/list');
  const lp = [...responseProblems(list.msg, list.id), ...toolsListProblems(resultOf(list.msg))];
  checks.add(
    'tools/list shapes (name, schema, annotations)',
    lp.length === 0,
    lp.join('; ') || `${toolsOf(resultOf(list.msg)).length} tools`,
  );
  const tools = toolsOf(resultOf(list.msg));
  report.tools = tools.map((t) => t.name);
  for (const t of tools) {
    if (t.annotations.readOnlyHint !== true) {
      checks.gap(`${t.name}: representative call`, 'write tool — not called by QA');
      continue;
    }
    const args = argsFor(t.inputSchema, argCtx);
    const call = await c.request('tools/call', { name: t.name, arguments: args });
    const res = resultOf(call.msg);
    const p = [...responseProblems(call.msg, call.id), ...toolResultProblems(res)];
    if (res?.isError === true) p.push(`isError: ${textOf(res).slice(0, 160)}`);
    report.latency.push({
      tool: t.name,
      ms: call.ms,
      isError: typeof res?.isError === 'boolean' ? res.isError : null,
    });
    checks.add(
      `${t.name} ${JSON.stringify(args)}`,
      p.length === 0,
      p.join('; ') || `${Math.round(call.ms)} ms, ${textOf(res).length} chars`,
    );
    if (t.name === 'explore' && res) {
      const ep = exploreProblems(textOf(res));
      checks.add(
        'explore text parses with dz regexes',
        ep.length === 0,
        ep.join('; ') || 'definitions + numbered blocks',
      );
    }
    const accepted = [];
    for (const bad of badArgsFor(t.inputSchema, argCtx)) {
      const b = await c.request('tools/call', { name: t.name, arguments: bad.args });
      if (!refused(b.msg)) accepted.push(bad.label);
    }
    checks.add(
      `${t.name}: bad arguments refused (isError or -32602)`,
      accepted.length === 0,
      accepted.length ? `accepted: ${accepted.join(', ')}` : 'all refused',
    );
  }
  if (!tools.some((t) => t.name === 'explore'))
    checks.gap('explore text parses with dz regexes', 'no explore tool yet');
  const unknown = await c.request('tools/call', { name: 'qa_no_such_tool', arguments: {} });
  checks.add(
    'unknown tool → -32602',
    errorCode(unknown.msg) === -32602,
    `code ${errorCode(unknown.msg)}`,
  );
  return tools;
}

async function cancellation(c: McpClient, checks: Checks, tool: string, args: Json): Promise<void> {
  const id = c.newId();
  c.send({ jsonrpc: '2.0', id, method: 'tools/call', params: { name: tool, arguments: args } });
  c.notify('notifications/cancelled', { requestId: id, reason: 'qa' });
  const ping = await c.request('ping');
  const late = await c.wait(id, 2000);
  checks.add(
    'cancelled request: session survives, at most one response',
    resultOf(ping.msg) !== null &&
      c.received.filter((r) => JSON.stringify((r.msg as { id?: Json }).id) === String(id)).length <=
        1,
    late
      ? 'answered (finished before the cancel landed — allowed)'
      : 'no response (cancel honoured)',
  );
}

async function missingIndex(bin: string, scratch: Scratch, checks: Checks, argCtx: ArgContext) {
  const empty = join(scratch.dir, 'no-index');
  mkdirSync(empty, { recursive: true });
  await using c = new McpClient(serveArgv(bin), empty, {
    XDG_CACHE_HOME: join(scratch.dir, 'empty-cache'),
  });
  await c.request('initialize', INIT_PARAMS);
  c.notify('notifications/initialized');
  const tools = toolsOf(resultOf((await c.request('tools/list')).msg)).filter(
    (t) => t.name !== 'status' && t.annotations.readOnlyHint === true,
  );
  if (tools.length === 0) {
    checks.gap('missing index → isError (dz contract item 3)', 'no index-backed tool exposed yet');
    return;
  }
  const succeeded: string[] = [];
  for (const t of tools) {
    const r = await c.request('tools/call', {
      name: t.name,
      arguments: argsFor(t.inputSchema, argCtx),
    });
    if (resultOf(r.msg)?.isError !== true) succeeded.push(t.name);
  }
  checks.add(
    'missing index → isError (dz contract item 3)',
    succeeded.length === 0,
    succeeded.length
      ? `answered without an index: ${succeeded.join(', ')}`
      : `${tools.length} tools refused`,
  );
}

export async function mcpRepo(target: Target): Promise<McpReport> {
  using scratch = new Scratch(`mcp-${target.name}`);
  const tree = join(scratch.dir, 'tree');
  const { root, files } = await snapshotTree(target.root, tree, target.subdir);
  const bin = ulspBin();
  const ctx: Ctx = {
    bin,
    root,
    cacheHome: scratch.cacheHome,
    scratch: scratch.dir,
    timeoutMs: 15 * 60_000,
  };
  const checks = new Checks();
  const report: McpReport = { repo: target.name, tools: [], checks: checks.list, latency: [] };

  step(`${target.name}: indexing the scratch copy`);
  const init = await ulsp(ctx, 'init');
  checks.add(
    'ulsp init before the session',
    init.problem === null,
    init.problem ?? `${Math.round(init.timed.ms)} ms`,
  );
  const sample = init.problem ? { picked: [] } : await sampleSymbols(ctx, files, 3);
  const argCtx: ArgContext = {
    symbols: sample.picked.map((p) => p.name),
    files: sample.picked.map((p) => p.path),
  };

  step(`${target.name}: MCP session`);
  {
    await using c = new McpClient(serveArgv(bin), root, { XDG_CACHE_HOME: scratch.cacheHome });
    await lifecycle(c, checks);
    const tools = await exerciseTools(c, checks, argCtx, report);
    const target = tools.find((t) => t.name === 'explore') ?? tools[0];
    if (target) await cancellation(c, checks, target.name, argsFor(target.inputSchema, argCtx));
    const eof = await c.closeAndTimeExit(EOF_GIVE_UP_MS);
    checks.add(
      `exit on stdin EOF within ${EOF_EXIT_MS} ms, code 0`,
      eof.ms !== null && eof.ms <= EOF_EXIT_MS && eof.code === 0,
      eof.ms === null ? 'still running' : `${Math.round(eof.ms)} ms, code ${eof.code}`,
    );
    checks.add(
      'stdout carries only JSON-RPC lines',
      c.unparsable.length === 0,
      c.unparsable.slice(0, 2).join(' | ') || 'clean',
    );
  }
  await missingIndex(bin, scratch, checks, argCtx);
  return report;
}

export function mcpTables(r: McpReport): string {
  const lat = r.latency.map((l) => l.ms);
  return [
    `**MCP session — ${r.repo}** (tools: ${r.tools.join(', ') || 'none'}; call p50 ${lat.length ? ms(median(lat)) : '—'}, p99 ${lat.length ? ms(percentile(lat, 99)) : '—'})\n`,
    markdownTable(
      ['check', 'verdict', 'detail'],
      r.checks.map((c) => [c.name, c.verdict, c.detail]),
    ),
  ].join('\n');
}

export async function mcpMain(args: string[]): Promise<number> {
  const report = await mcpRepo(await resolveTarget(args[0] ?? 'universal-lsp'));
  const out = reportDir(new Date());
  await Bun.write(join(out, `mcp-${report.repo}.json`), `${JSON.stringify(report, null, 2)}\n`);
  console.log(`\n${mcpTables(report)}\n`);
  const failed = report.checks.filter((c) => c.verdict === 'fail').length;
  if (failed) warn(`${failed} failed MCP checks — JSON in ${out}`);
  else ok(`MCP session clean — JSON in ${out}`);
  return failed ? 1 : 0;
}

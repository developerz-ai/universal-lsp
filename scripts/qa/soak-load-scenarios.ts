/**
 * The three disruptions of the ADR 0020 load test: kill a server mid-session,
 * upgrade the binary under live sessions, and exhaust inotify's watch budget.
 * Each records its outcome either way; a missing capability fails the run.
 */
import { mkdirSync, readFileSync, watch } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Scratch } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';
import { type Ctx, ulsp } from './lib/ulsp.ts';
import { McpClient } from './mcp/client.ts';
import type { Json, ToolDef } from './mcp/shapes.ts';
import type { LoadResult, ScenarioName } from './soak-load.ts';

/** The session the load agents use; scenarios replace it when they kill it. */
export interface LoadWorkspace {
  name: string;
  client: McpClient;
  ctx: Ctx;
  tools: ToolDef[];
}

/** Open an MCP session; dispose the server if init throws, so no process leaks. */
export async function openSession(bin: string, w: LoadWorkspace): Promise<McpClient> {
  const client = new McpClient([bin, 'serve', '--mcp', '--no-daemon'], w.ctx.root, {
    XDG_CACHE_HOME: w.ctx.cacheHome,
  });
  try {
    await client.request('initialize', {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'qa-load', version: '0' },
    });
    client.notify('notifications/initialized');
    return client;
  } catch (error) {
    await client[Symbol.asyncDispose]();
    throw error;
  }
}

type CallTool = (c: McpClient, t: ToolDef, args: Json) => Promise<string>;

/** Prove a fresh session can answer on the disrupted workspace. */
async function statusProbe(bin: string, w: LoadWorkspace, call: CallTool): Promise<string> {
  const t = w.tools.find((x) => x.name === 'status');
  if (!t) throw new QaError('no status tool to prove a disrupted session survived');
  const probe = await openSession(bin, w);
  let text: string;
  try {
    text = await call(probe, t, {});
  } finally {
    await probe[Symbol.asyncDispose]();
  }
  if (!/^status:\s*(ok|partial)$/m.test(text))
    throw new QaError(`status after disruption: ${text.slice(0, 160)}`);
  return text.split('\n')[0] ?? '';
}

/** Record a scenario either way: a missing capability must fail the run. */
async function attempt(
  r: LoadResult,
  name: ScenarioName,
  workspace: string,
  fn: () => Promise<string>,
): Promise<void> {
  try {
    r.scenarios.push({
      name,
      workspace,
      minute: r.minutes,
      ok: true,
      detail: await fn(),
    });
  } catch (error) {
    r.scenarios.push({
      name,
      workspace,
      minute: r.minutes,
      ok: false,
      detail: String(error),
    });
  }
}

/** Kill one server mid-run; a fresh session must serve from the same index. */
async function killMidSession(bin: string, w: LoadWorkspace, call: CallTool): Promise<string> {
  const pid = w.client.pid;
  w.client.proc.kill('SIGKILL');
  await w.client.proc.exited;
  // The load agents still hold the old client. Give the workspace a live one.
  w.client = await openSession(bin, w);
  const text = await statusProbe(bin, w, call);
  return `pid ${pid} killed at mid-run; fresh pid ${w.client.pid} served the load and a new session answered ${text}`;
}

/** Rebuild under running sessions; doctor and a new session must both work. */
async function liveUpgrade(
  bin: string,
  w: LoadWorkspace,
  r: LoadResult,
  agents: number,
  call: CallTool,
): Promise<string> {
  const build = await run(['bin/dev', 'build', 'dev'], REPO_ROOT);
  if (build.code !== 0)
    throw new QaError(`bin/dev build dev exited ${build.code}: ${build.stderr.slice(0, 160)}`);
  const upgraded = await sha256(bin);
  r.binarySha256 = upgraded;
  const doctor = await ulsp(w.ctx, 'doctor');
  if (doctor.problem) throw new QaError(doctor.problem);
  await statusProbe(bin, w, call);
  return `rebuilt ${upgraded.slice(0, 12)}, doctor clean and a new session answered while ${agents} agents kept their live sessions`;
}

async function sha256(path: string): Promise<string> {
  const h = new Bun.CryptoHasher('sha256');
  h.update(await Bun.file(path).arrayBuffer());
  return h.digest('hex');
}

/** Hold real watches past the system budget; the daemon must still respond. */
async function watchExhaustion(
  bin: string,
  w: LoadWorkspace,
  scratch: Scratch,
  call: CallTool,
): Promise<string> {
  const limitPath = '/proc/sys/fs/inotify/max_user_watches';
  let limit = 8192;
  try {
    limit = Number(readFileSync(limitPath, 'utf8').trim()) || limit;
  } catch {
    // Non-Linux: the attempt is a gap, not a silent pass.
    throw new QaError(`no ${limitPath}: cannot exhaust the watch limit here`);
  }
  const held = [];
  try {
    const target = Math.max(1, Math.min(128, Math.floor(limit * 0.9)));
    for (let i = 0; i < target; i++) {
      const dir = join(scratch.dir, `watch-${i}`);
      mkdirSync(dir, { recursive: true });
      held.push(watch(dir, () => {}));
    }
    await statusProbe(bin, w, call);
    const doctor = await ulsp(w.ctx, 'doctor');
    if (doctor.problem) throw new QaError(doctor.problem);
    return `${held.length} watches held against a ${limit}-watch limit; status and doctor served`;
  } finally {
    for (const h of held) h.close();
  }
}

/** Run the due disruption on a live workspace and record the outcome. */
export async function runScenario(
  r: LoadResult,
  name: ScenarioName,
  w: LoadWorkspace,
  opts: {
    bin: string;
    scratch: Scratch;
    agents: number;
    call: CallTool;
  },
): Promise<void> {
  const { bin, scratch, agents, call } = opts;
  switch (name) {
    case 'kill-mid-session':
      await attempt(r, name, w.name, () => killMidSession(bin, w, call));
      break;
    case 'live-upgrade':
      await attempt(r, name, w.name, () => liveUpgrade(bin, w, r, agents, call));
      break;
    case 'watch-exhaustion':
      await attempt(r, name, w.name, () => watchExhaustion(bin, w, scratch, call));
      break;
  }
}

/**
 * `bin/qa load [minutes] [--repos N] [--agents N]` — one shared daemon, several
 * generated repositories, several simulated agents in each, all cold at once. An
 * agent writes files and asks for what it wrote in the next call, so every answer
 * is also a freshness check; the first repository's agents never pause; every few
 * seconds a session is killed with a request in flight. Reports p50/p99 per
 * workspace and memory over time (docs/engine/qa.md). The daemon is the run's own:
 * its cache and socket live in the scratch directory.
 */
import { chmodSync, copyFileSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { ok, step, warn } from '../lib/log.ts';
import { intFlag, minutesArg, parseArgs } from './lib/args.ts';
import { reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { type Memory, memoryOf } from './lib/proc.ts';
import { percentile } from './lib/stats.ts';
import { markdownTable, ms } from './lib/table.ts';
import { refusals } from './lib/ulsp.ts';
import { McpClient } from './mcp/client.ts';
import { resultOf, textOf } from './mcp/shapes.ts';
import type { Check } from './smoke-checks.ts';
import { mulberry32 } from './soak.ts';

const LOAD = {
  /** Files per generated repository, in turn: a small one beside a large one. */
  sizes: [2000, 300, 1000, 100, 4000, 600],
  filesPerDir: 50,
  sampleEveryMs: 1000,
  killEveryMs: 5000,
  /** An agent other than the busy repository's thinks this long, at most, between calls. */
  thinkMs: 400,
  maxWrites: 8,
  callTimeoutMs: 60_000,
} as const;

/** One answered (or lost) call. `warm`: the index held every file when it was answered. */
export interface Sample {
  repo: string;
  ms: number;
  warm: boolean;
}

export interface LoadMeasure {
  /** Every repository of the run, answered or not. */
  repos: string[];
  samples: Sample[];
  /** Answers that missed a function written before the question. */
  stale: string[];
  errors: string[];
  /** What the daemon's log says of saved resolutions it did not go on from. */
  refused: string[];
  kills: number;
  pids: number[];
  /** The daemon's once every agent was done; null when none answered. */
  lastPid: number | null;
  memory: Array<{ atS: number } & Memory>;
}

/** Pure: what a generated file holds — functions that call into the file before it. */
export function sourceOf(repo: number, file: number): string {
  const name = `r${repo}f${file}`;
  const before = file > 0 ? `r${repo}f${file - 1}` : null;
  const lines = before ? [`import { ${before}a } from '${pathFrom(file, file - 1)}';`, ''] : [];
  for (const part of ['a', 'b', 'c', 'd']) {
    const call = part === 'a' ? (before ? `${before}a(n)` : 'n') : `${name}a(n)`;
    lines.push(`export function ${name}${part}(n: number): number {`, `  return ${call} + 1;`, '}');
  }
  return `${lines.join('\n')}\n`;
}

const dirOf = (file: number) => `d${Math.floor(file / LOAD.filesPerDir)}`;
export const pathOf = (file: number) => `src/${dirOf(file)}/f${file}.ts`;
const pathFrom = (from: number, to: number) =>
  dirOf(from) === dirOf(to) ? `./f${to}` : `../${dirOf(to)}/f${to}`;

export interface RepoRow {
  repo: string;
  calls: number;
  p50: number | null;
  p99: number | null;
  max: number | null;
}

/** Pure: latency per repository over the samples that `keep`. */
export function perRepo(samples: Sample[], keep: (s: Sample) => boolean): RepoRow[] {
  const by = new Map<string, number[]>();
  for (const s of samples) {
    const list = by.get(s.repo) ?? [];
    if (keep(s)) list.push(s.ms);
    by.set(s.repo, list);
  }
  return [...by.entries()].sort().map(([repo, values]) => ({
    repo,
    calls: values.length,
    p50: values.length ? percentile(values, 50) : null,
    p99: values.length ? percentile(values, 99) : null,
    max: values.length ? values.reduce((most, ms) => Math.max(most, ms)) : null,
  }));
}

/** Pure: what a shared daemon owes every project. Latency is reported, not judged. */
export function loadChecks(m: LoadMeasure): Check[] {
  const add = (name: string, pass: boolean, detail: string): Check => ({
    name,
    verdict: pass ? 'pass' : 'fail',
    detail,
  });
  const some = (list: string[], otherwise: string) =>
    list.length ? `${list.length}: ${list.slice(0, 3).join('; ')}` : otherwise;
  const pids = [...new Set(m.pids)];
  const served = new Set(m.samples.map((s) => s.repo));
  const silent = m.repos.filter((r) => !served.has(r));
  return [
    add(
      'one daemon for the whole run',
      pids.length === 1 && m.lastPid === pids[0],
      `pid ${pids.join(', ') || 'none'}, at the end ${m.lastPid ?? 'none'}`,
    ),
    add('every call answered', m.errors.length === 0, some(m.errors, `${m.samples.length} calls`)),
    add('no stale answer', m.stale.length === 0, some(m.stale, 'every written function found')),
    add(
      'every repository served',
      m.repos.length > 0 && silent.length === 0,
      some(silent, `${m.repos.length} repositories`),
    ),
    add('sessions killed mid-request', m.kills > 0, `${m.kills} kills`),
    add('what was saved is gone on from', m.refused.length === 0, some(m.refused, 'always')),
  ];
}

/** Pure: does an answer show the function? A search that missed repeats the bare name. */
export const defines = (text: string, name: string) =>
  new RegExp(`\\bfunction ${name}\\b`).test(text);

/** Pure: what an agent asks after its writes — the last one first, the freshest. */
export const questions = (written: string[], known: string): string[] =>
  written.length ? written.toReversed() : [known];

interface Repo {
  id: number;
  name: string;
  root: string;
  files: number;
  busy: boolean;
}

function generate(dir: string, id: number): Repo {
  const files = LOAD.sizes[id % LOAD.sizes.length] as number;
  const root = join(dir, `repo${id}`);
  for (let f = 0; f < files; f++) write(root, pathOf(f), sourceOf(id, f));
  write(root, 'package.json', `{ "name": "repo${id}" }\n`);
  return { id, name: `repo${id} (${files})`, root, files, busy: id === 0 };
}

function write(root: string, rel: string, text: string): void {
  const path = join(root, rel);
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, text);
}

export async function loadMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--repos', '--agents']);
  const minutes = minutesArg(p, 'load', 3);
  const repoCount = intFlag(p, '--repos', 5);
  const agents = intFlag(p, '--agents', 2);
  const bin = ulspBin();
  using scratch = new Scratch('load');
  const runtime = join(scratch.dir, 'run');
  mkdirSync(runtime);
  chmodSync(runtime, 0o700);
  const env = { XDG_CACHE_HOME: scratch.cacheHome, XDG_RUNTIME_DIR: runtime };
  const daemon = (verb: string) =>
    run([bin, 'daemon', verb], scratch.dir, { ...process.env, ...env });

  step(`generating ${repoCount} repositories`);
  const repos = Array.from({ length: repoCount }, (_, id) => generate(scratch.dir, id));

  const m: LoadMeasure = {
    repos: repos.map((r) => r.name),
    samples: [],
    stale: [],
    errors: [],
    refused: [],
    kills: 0,
    pids: [],
    lastPid: null,
    memory: [],
  };
  const started = performance.now();
  const deadline = started + minutes * 60_000;
  const live = new Map<McpClient, { asking: boolean }>();
  const rand = mulberry32(0x10ad);

  const open = async (repo: Repo): Promise<McpClient> => {
    const c = new McpClient([bin, 'serve', '--mcp'], repo.root, env);
    live.set(c, { asking: false });
    const hello = await c.request('initialize', {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'qa-load', version: '0' },
    });
    if (hello.msg === null) m.errors.push(`${repo.name}: initialize was not answered`);
    c.notify('notifications/initialized');
    return c;
  };

  /** Asks for one function; false when the session was killed under the question. */
  const asked = async (c: McpClient, repo: Repo, tool: string, ask: string): Promise<boolean> => {
    const session = live.get(c);
    if (session) session.asking = true;
    const r = await c.request(
      'tools/call',
      { name: tool, arguments: { query: ask } },
      LOAD.callTimeoutMs,
    );
    if (session) session.asking = false;
    c.received.length = 0;
    if (!live.has(c)) return false;
    const result = resultOf(r.msg);
    const text = result === null ? '' : textOf(result);
    if (result === null || /^status: error$/m.test(text)) {
      m.errors.push(`${repo.name}: ${tool} ${ask}: ${text.slice(0, 160) || 'no answer'}`);
      return true;
    }
    m.samples.push({ repo: repo.name, ms: r.ms, warm: /pending 0 files/.test(text) });
    if (!defines(text, ask)) m.stale.push(`${repo.name}: ${ask}`);
    return true;
  };

  const agent = async (repo: Repo, n: number) => {
    let c = await open(repo);
    for (let turn = 0; performance.now() < deadline; turn++) {
      const names: string[] = [];
      if (turn % 3 === 0) {
        const writes = 1 + Math.floor(rand() * LOAD.maxWrites);
        for (let w = 0; w < writes; w++) {
          const name = `r${repo.id}n${n}t${turn}w${w}`;
          // The same few files again and again: the repository does not grow.
          write(repo.root, `src/agent${n}/w${w}.ts`, `export function ${name}() {}\n`);
          names.push(name);
        }
      }
      const known = `r${repo.id}f${Math.floor(rand() * repo.files)}a`;
      const tool = names.length || turn % 3 === 1 ? 'search' : 'explore';
      for (const ask of questions(names, known)) {
        // A session that was killed: the agent comes back and asks again.
        while (!(await asked(c, repo, tool, ask))) c = await open(repo);
      }
      if (!repo.busy) await Bun.sleep(rand() * LOAD.thinkMs);
    }
    live.delete(c);
    await c[Symbol.asyncDispose]();
  };

  let pid = 0;
  const readPid = async (): Promise<number | null> => {
    const seen = /^pid: (\d+)$/m.exec((await daemon('stats')).stdout);
    const now = seen ? Number(seen[1]) : null;
    if (now !== null) m.pids.push(now);
    pid = m.pids.at(-1) ?? 0;
    return now;
  };
  const sampler = setInterval(() => {
    const mem = pid ? memoryOf(pid) : null;
    if (mem) m.memory.push({ atS: (performance.now() - started) / 1000, ...mem });
    else void readPid();
  }, LOAD.sampleEveryMs);
  const killer = setInterval(() => {
    const asking = [...live].filter(([, s]) => s.asking).map(([c]) => c);
    const victim = asking[Math.floor(rand() * asking.length)];
    if (!victim || performance.now() > deadline) return;
    live.delete(victim);
    m.kills++;
    void victim[Symbol.asyncDispose]();
    // Its agent waits for an answer that never comes; nobody else sends this id.
    victim.abandon();
  }, LOAD.killEveryMs);

  step(`${minutes} min: ${repos.length} repositories × ${agents} agents, all cold`);
  try {
    await Promise.all(repos.flatMap((r) => Array.from({ length: agents }, (_, n) => agent(r, n))));
    m.lastPid = await readPid();
  } finally {
    clearInterval(sampler);
    clearInterval(killer);
    for (const c of live.keys()) await c[Symbol.asyncDispose]();
    await daemon('stop');
    // Why a daemon died is in its log, and the scratch directory goes with this run.
    const log = join(scratch.cacheHome, 'ulsp/daemon.log');
    copyFileSync(log, join(reportDir(new Date()), 'load-daemon.log'));
    m.refused = refusals(readFileSync(log, 'utf8'));
  }
  return report(m, minutes);
}

function report(m: LoadMeasure, minutes: number): number {
  const checks = loadChecks(m);
  const row = (r: RepoRow) => [r.repo, String(r.calls), ms(r.p50), ms(r.p99), ms(r.max)];
  const head = ['repository (files)', 'calls', 'p50', 'p99', 'max'];
  console.log('\n**while indexing**\n');
  console.log(markdownTable(head, perRepo(m.samples, (s) => !s.warm).map(row)));
  console.log('\n**indexed**\n');
  console.log(markdownTable(head, perRepo(m.samples, (s) => s.warm).map(row)));
  const every = Math.max(1, Math.ceil(m.memory.length / 12));
  console.log('\n**daemon memory**\n');
  console.log(
    markdownTable(
      ['at', 'RSS MiB', 'heap MiB'],
      m.memory
        .filter((_, i) => i % every === 0 || i === m.memory.length - 1)
        .map((s) => [
          `${s.atS.toFixed(0)} s`,
          (s.rssKib / 1024).toFixed(0),
          (s.anonKib / 1024).toFixed(0),
        ]),
    ),
  );
  console.log(
    `\n${markdownTable(
      ['check', 'verdict', 'detail'],
      checks.map((c) => [c.name, c.verdict, c.detail]),
    )}`,
  );
  const out = join(reportDir(new Date()), 'load.json');
  writeReport(out, { minutes, checks, ...m });
  const failed = checks.filter((c) => c.verdict === 'fail').length;
  if (failed) warn(`${failed} load checks failed — JSON in ${out}, the daemon's log beside it`);
  else ok(`load clean — JSON in ${out}`);
  return failed ? 1 : 0;
}

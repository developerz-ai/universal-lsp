/**
 * `bin/qa daemon-soak <repo...>` — one daemon of the run's own, real repositories held for
 * an hour by simulated agents, and what happens to a daemon on a long day: branch switches,
 * a SIGKILL mid-session (twice), an upgrade with sessions live, idle workspaces offloaded
 * and reloaded, and, in a namespace of its own, an exhausted watch limit. Reports p50/p99
 * per workspace, memory over time, reload and recovery latency (docs/engine/qa.md).
 *
 * Targets are only read: each is cloned (`git clone --local --no-hardlinks`) into the
 * scratch directory, and every write, checkout and cache stays there.
 */
import { existsSync, readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

import { run } from '../../lib/cmd.ts';
import { ok, step, warn } from '../../lib/log.ts';
import { intFlag, parseArgs } from '../lib/args.ts';
import { reportDir, Scratch, ulspBin, writeReport } from '../lib/paths.ts';
import { memoryOf } from '../lib/proc.ts';
import { QaError } from '../lib/stats.ts';
import { refusals } from '../lib/ulsp.ts';
import { agent, connect, type RunState, settle } from './agents.ts';
import { Crew } from './crew.ts';
import { parseWorkspaces, SoakDaemon } from './daemon.ts';
import { labels, type PlannedEvent, refuseUnsupported, schedule } from './plan.ts';
import { cloneRepo, type SoakRepo, switchBranch, writeIn } from './repos.ts';
import { type Lingering, linger, upgrade } from './upgrade.ts';
import { type SoakMeasure, soakChecks, soakMarkdown } from './verdicts.ts';
import { watchLimitDaemon, watchLimitPhase } from './watch-limit.ts';

const SOAK = {
  sampleEveryMs: 5_000,
  statusEvery: 6,
  switchEveryMs: 180_000,
  settleCapMs: 300_000,
} as const;

const VALUED = ['--minutes', '--agents', '--upgrade-from', '--watch-limit', '--idle-ms'];

const now = (s: RunState) => performance.now() - s.started;

/** Waits for `atMs`; false when the run is stopped before. */
async function until(s: RunState, atMs: number): Promise<boolean> {
  for (let wait = atMs - now(s); wait > 0 && !s.stop.signal.aborted; wait = atMs - now(s))
    await Bun.sleep(Math.min(wait, 500));
  return !s.stop.signal.aborted;
}

/** A session of the driver's own: settles the workspace a switch changed, as an agent would. */
async function settled(s: RunState, repo: SoakRepo): Promise<{ ms: number | null; last: string }> {
  const c = connect(s, repo.root);
  try {
    await c.request('initialize', {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'qa', version: '0' },
    });
    c.notify('notifications/initialized');
    return await settle(c, SOAK.settleCapMs, undefined, s.stop.signal);
  } finally {
    await c[Symbol.asyncDispose]();
  }
}

/** What the event driver needs beside the run state. */
interface Driver {
  repos: SoakRepo[];
  /** Per repository index: whether its clone is checked out away from home. */
  away: Map<number, boolean>;
  bin: string;
  version: string;
  lingering: Lingering | null;
}

async function fire(s: RunState, e: PlannedEvent, d: Driver) {
  const atS = now(s) / 1000;
  if (e.kind === 'daemon-kill') {
    const pid = await s.daemon.pid();
    // One time for the kill, its event and the answers it is owed (verdicts.ts matches them).
    const at = now(s);
    if (pid === null) {
      s.m.events.push({
        kind: e.kind,
        atS: at / 1000,
        ms: null,
        ok: false,
        detail: 'no daemon to kill',
      });
      return;
    }
    s.kills.push(at);
    s.daemon.kill(pid);
    s.m.pidsAtKill.push(pid);
    const ms = await s.daemon.gone(pid, 10_000);
    s.m.events.push({
      kind: e.kind,
      atS: at / 1000,
      ms,
      ok: ms !== null,
      detail: `SIGKILL pid ${pid}`,
    });
  } else if (e.kind === 'upgrade') {
    s.m.events.push(await upgrade(s, d.bin, d.version, d.lingering));
  } else {
    const repo = d.repos[e.repo as number] as SoakRepo;
    const toAway = !(d.away.get(repo.index) ?? false);
    const { changedFiles } = await switchBranch(s.scratch, repo, toAway);
    d.away.set(repo.index, toAway);
    s.switchedAt.set(repo.index, now(s));
    const r = await settled(s, repo);
    s.m.events.push({
      kind: e.kind,
      atS,
      repo: repo.label,
      ms: r.ms,
      ok: r.ms !== null,
      detail: `${toAway ? 'away' : 'home'}, ${changedFiles} files differ; ${r.last}`,
    });
  }
}

async function sample(s: RunState, done: () => boolean): Promise<void> {
  const pids = new Set<number>();
  for (let tick = 0; !done(); tick++) {
    const pid = await s.daemon.pid();
    if (pid !== null) pids.add(pid);
    let loaded: number | null = null;
    if (tick % SOAK.statusEvery === 0) {
      const rows = parseWorkspaces(await s.daemon.control('status'));
      loaded = rows.filter((w) => w.state === 'warm' || w.state === 'indexing').length;
    }
    let rssKib = 0;
    let anonKib = 0;
    let daemons = 0;
    for (const p of pids) {
      const mem = s.daemon.owns(p) ? memoryOf(p) : null;
      if (mem === null) pids.delete(p);
      else {
        rssKib += mem.rssKib;
        anonKib += mem.anonKib;
        daemons++;
      }
    }
    const load1 = Number(readFileSync('/proc/loadavg', 'utf8').split(' ')[0]);
    if (daemons > 0)
      s.m.memory.push({ atS: now(s) / 1000, load1, rssKib, anonKib, daemons, loaded });
    await Bun.sleep(SOAK.sampleEveryMs);
  }
}

export async function daemonSoakMain(args: string[]): Promise<number> {
  const p = parseArgs(args, VALUED);
  refuseUnsupported({
    platform: process.platform,
    repos: p.positional.length,
    uid: process.getuid?.() ?? null,
    watchLimit: p.values['--watch-limit'] !== undefined,
  });
  const minutes = Number(p.values['--minutes'] ?? 60);
  if (!Number.isFinite(minutes * 60_000) || minutes <= 0)
    throw new QaError(`--minutes must be a finite number > 0, got ${p.values['--minutes']}`);
  const agents = intFlag(p, '--agents', 1);
  const idleMs = intFlag(p, '--idle-ms', 240_000);
  const watchLimit =
    p.values['--watch-limit'] === undefined ? null : intFlag(p, '--watch-limit', 1);
  const bin = ulspBin();
  const oldBin =
    p.values['--upgrade-from'] === undefined ? null : resolve(p.values['--upgrade-from']);
  if (oldBin !== null && !existsSync(oldBin))
    throw new QaError(`--upgrade-from ${oldBin}: no such binary`);
  for (const r of p.positional)
    if (!existsSync(join(r, '.git')))
      throw new QaError(`${r} is not a git checkout (the soak clones it)`);

  using scratch = new Scratch('daemon-soak');
  const limited = watchLimit === null ? null : watchLimitDaemon(scratch.dir);
  step(`cloning ${p.positional.length} repositories into ${scratch.dir}`);
  const repos: SoakRepo[] = [];
  for (const [i, source] of p.positional.entries())
    repos.push(await cloneRepo(source, scratch.dir, i));
  for (const [i, label] of labels(repos).entries()) (repos[i] as SoakRepo).label = label;

  const daemon = new SoakDaemon(join(scratch.dir, 'd'), idleMs);
  const version = async (b: string) => (await run([b, '--version'])).stdout.trim();
  if (oldBin === null) daemon.install(bin);
  else daemon.install(oldBin, await version(oldBin));
  const m: SoakMeasure = {
    minutes,
    repos: repos.map((r) => ({ label: r.label, files: r.files })),
    planned: { kills: 0, switches: 0 },
    samples: [],
    stale: [],
    errors: [],
    incomplete: [],
    retried: [],
    losses: [],
    refused: 0,
    askedAfterKill: [],
    events: [],
    idles: [],
    memory: [],
    pidsAtKill: [],
    lastPid: null,
    upgrade:
      oldBin === null
        ? null
        : {
            from: await version(oldBin),
            to: null,
            oldAnsweredAfter: 0,
            oldExitMs: null,
            overlapMs: null,
          },
    watchLimit: null,
  };
  const started = performance.now();
  const s: RunState = {
    scratch: scratch.dir,
    daemon,
    m,
    started,
    deadline: started + minutes * 60_000,
    stop: new AbortController(),
    cycle: { activeMs: Math.max(60_000, idleMs * 0.75), idleMs: idleMs + 60_000 },
    kills: [],
    upgradeAt: null,
    binary: oldBin === null ? 'new' : 'old',
    switchedAt: new Map(),
    oldSessions: 0,
    lastOldClose: null,
  };
  const events = schedule({
    minutes,
    repos: repos.length,
    upgrade: oldBin !== null,
    // Only repositories that never idle: a switch is a use, and would hide an offload.
    switchable: repos.filter((r) => r.away !== null && r.index % 2 === 0).map((r) => r.index),
    switchEveryMs: SOAK.switchEveryMs,
  });
  m.planned = {
    kills: events.filter((e) => e.kind === 'daemon-kill').length,
    switches: events.filter((e) => e.kind === 'branch-switch').length,
  };
  step(`${minutes} min: ${repos.map((r) => r.label).join(', ')}; ${events.length} events`);
  let finished = false;
  const sampler = sample(s, () => finished);
  // The finally below awaits it and rethrows its failure once the daemon is stopped; until
  // then a rejection must not end the process unhandled, with the daemon left running.
  sampler.catch(() => undefined);
  try {
    // Inside: a lingering session that fails leaves no daemon and no sampler running.
    const d: Driver = {
      repos,
      away: new Map(),
      bin,
      version: await version(bin),
      lingering: oldBin === null ? null : await linger(s, repos),
    };
    const crew = new Crew(() => {
      s.deadline = performance.now(); // where the agents end
      s.stop.abort();
    });
    const driver = async () => {
      for (const e of events) {
        if (!(await until(s, e.atMs))) return;
        // The upgrade's overlap lasts minutes: switches and kills go on beside it.
        if (e.kind === 'upgrade') crew.start(fire(s, e, d));
        else await fire(s, e, d);
      }
    };
    crew.start(driver());
    for (const r of repos) for (let n = 0; n < agents; n++) crew.start(agent(s, r, n));
    await crew.done();
    m.lastPid = await daemon.pid();
  } finally {
    finished = true;
    // The daemon stops whatever the sampler did: its failure still surfaces after.
    try {
      await sampler;
    } finally {
      await daemon.control('stop');
      const log = join(daemon.env.XDG_CACHE_HOME as string, 'ulsp/daemon.log');
      const dir = reportDir(new Date());
      if (existsSync(log)) {
        const text = readFileSync(log);
        writeIn(dir, dir, 'daemon-soak-daemon.log', text);
        // An error since 1.5: what the release before it warned of is not judged here.
        const lines = refusals(text.toString('utf8'));
        m.refused = lines.filter((line) => line.includes('"level":"error"')).length;
      }
    }
  }
  if (m.upgrade !== null && s.upgradeAt !== null) {
    const after = (s.upgradeAt ?? 0) / 1000;
    m.upgrade.oldAnsweredAfter = m.samples.filter(
      (x) => x.binary === 'old' && x.sentS > after,
    ).length;
  }
  if (watchLimit !== null) {
    const largest = repos.reduce((a, b) => (b.files > a.files ? b : a));
    m.watchLimit = await watchLimitPhase(
      scratch.dir,
      limited as SoakDaemon,
      bin,
      largest,
      watchLimit,
    );
  }
  return report(m);
}

function report(m: SoakMeasure): number {
  const text = soakMarkdown(m);
  console.log(`\n${text}`);
  const dir = reportDir(new Date());
  writeReport(join(dir, 'daemon-soak.json'), { checks: soakChecks(m), ...m });
  writeIn(dir, dir, 'daemon-soak.md', text);
  const failed = soakChecks(m).filter((c) => c.verdict === 'fail').length;
  if (failed)
    warn(
      `${failed} daemon-soak checks failed: ${dir}/daemon-soak.{json,md}, the daemon's log beside them`,
    );
  else ok(`daemon soak clean: ${dir}/daemon-soak.{json,md}`);
  return failed ? 1 : 0;
}

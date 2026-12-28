/**
 * What a daemon soak measured, what it owes, and how it reads. Pure: the run fills a
 * `SoakMeasure`; checks, per-repository rows and the markdown come from it alone
 * (verdicts.test.ts).
 */
import { percentile } from '../lib/stats.ts';
import { markdownTable, ms } from '../lib/table.ts';
import type { Check } from '../smoke-checks.ts';
import { aggressive, CALL_TIMEOUT_MS, type EventKind, type SampleKind } from './plan.ts';

export interface Sample {
  repo: string;
  /** When the request this answers was sent (the last one, after retries), and when its answer was read. */
  sentS: number;
  atS: number;
  ms: number;
  tool: string;
  kind: SampleKind;
  /** The binary the session started: the run's old one before its upgrade, else new. */
  binary: 'old' | 'new';
  /** Times the answer said to ask again (still loading, partial) before it was complete. */
  retries: number;
}

export interface EventRecord {
  kind: EventKind;
  atS: number;
  repo?: string;
  /** Time the event's own work took: a switch until settled, a kill until pid gone. */
  ms: number | null;
  ok: boolean;
  detail: string;
}

export interface MemoryPoint {
  atS: number;
  /** The host's 1-minute load average: the machine is shared, and latency follows it. */
  load1: number;
  rssKib: number;
  anonKib: number;
  daemons: number;
  /** Workspaces loaded (not evicted), from `ulsp daemon status`; null between polls. */
  loaded: number | null;
}

export interface UpgradeRecord {
  from: string;
  to: string | null;
  oldAnsweredAfter: number;
  /** From the last old session's close to the old daemon's exit; null: it never exited. */
  oldExitMs: number | null;
  /**
   * From the upgrade until the new daemon held a complete index of a workspace an old
   * session still used (its writer: the old daemon); null: not within the overlap.
   */
  overlapMs: number | null;
}

export interface WatchLimitRecord {
  limit: number;
  /** Everything the phase needs was there, and it still could not measure: why. */
  failure: string | null;
  degraded: boolean;
  problem: string;
  /** Until an edit in a watched directory was answered; null: never in the time allowed. */
  watchedMs: number | null;
  /** The same in a directory the limit left unwatched. */
  unwatchedMs: number | null;
  alive: boolean;
}

/** A call without a complete answer when the run ended; `unanswered`: with none in time. */
export interface Incomplete {
  repo: string;
  why: 'loading' | 'partial' | 'unanswered';
  askedS: number;
  detail: string;
}

export interface SoakMeasure {
  minutes: number;
  repos: Array<{ label: string; files: number }>;
  /** What the schedule fired: a check of a scenario that never ran compares against it. */
  planned: { kills: number; switches: number };
  samples: Sample[];
  /** Answers that missed a definition written before the question. */
  stale: Array<{ repo: string; query: string; binary: 'old' | 'new'; atS: number; answer: string }>;
  errors: string[];
  /** Calls the end of the run cut short: never sampled as answered. */
  incomplete: Incomplete[];
  /** Answers that said to ask again: still loading, or partial (the tool contract). */
  retried: Array<{ repo: string; why: 'loading' | 'partial' }>;
  /** Sessions that ended under their agent. None may: not by a kill, not by the upgrade. */
  losses: string[];
  /** How often a daemon threw away the resolutions its cache had saved. Its log names files. */
  refused: number;
  events: EventRecord[];
  /** Each repository's first call (or retry) after each kill, run seconds: the answer it owes. */
  askedAfterKill: Array<{ repo: string; killS: number; atS: number }>;
  /** An idle period that ended: was the workspace offloaded when it did. */
  idles: Array<{ repo: string; offloaded: boolean }>;
  memory: MemoryPoint[];
  pidsAtKill: number[];
  lastPid: number | null;
  upgrade: UpgradeRecord | null;
  /** Null: the run had no --watch-limit; a string: why it could not run. */
  watchLimit: WatchLimitRecord | string | null;
}

const stat = (values: number[]) =>
  values.length === 0
    ? { n: 0, p50: null, p99: null, max: null }
    : {
        n: values.length,
        p50: percentile(values, 50),
        p99: percentile(values, 99),
        max: values.reduce((a, b) => Math.max(a, b)),
      };

export interface RepoRow {
  repo: string;
  files: number;
  calls: number;
  p50: number | null;
  p99: number | null;
  max: number | null;
  reloadP50: number | null;
  reloadMax: number | null;
  recoveryMax: number | null;
  switchSettleMax: number | null;
}

/** Pure: per repository — steady answers of the new binary, reloads, recoveries, switches. */
export function repoRows(m: SoakMeasure): RepoRow[] {
  return m.repos.map(({ label, files }) => {
    const mine = m.samples.filter((s) => s.repo === label && s.binary === 'new');
    const steady = stat(mine.filter((s) => s.kind === 'steady').map((s) => s.ms));
    const reload = stat(mine.filter((s) => s.kind === 'after-offload').map((s) => s.ms));
    const recovery = stat(mine.filter((s) => s.kind === 'after-kill').map((s) => s.ms));
    const switches = m.events.filter((e) => e.kind === 'branch-switch' && e.repo === label);
    const settle = stat(switches.flatMap((e) => (e.ms === null ? [] : [e.ms])));
    return {
      repo: label,
      files,
      calls: steady.n,
      p50: steady.p50,
      p99: steady.p99,
      max: steady.max,
      reloadP50: reload.p50,
      reloadMax: reload.max,
      recoveryMax: recovery.max,
      switchSettleMax: settle.max,
    };
  });
}

/** Pure: the memory timeline in `buckets` rows: the highest reading of each slice. */
export function memoryRows(points: MemoryPoint[], buckets: number): MemoryPoint[] {
  if (points.length === 0) return [];
  const end = points.reduce((a, p) => Math.max(a, p.atS), 0);
  const width = Math.max(end / buckets, 1);
  const rows = new Map<number, MemoryPoint>();
  for (const p of points) {
    const b = Math.min(Math.floor(p.atS / width), buckets - 1);
    const seen = rows.get(b);
    rows.set(b, {
      atS: Math.round((b + 1) * width),
      rssKib: Math.max(seen?.rssKib ?? 0, p.rssKib),
      anonKib: Math.max(seen?.anonKib ?? 0, p.anonKib),
      daemons: Math.max(seen?.daemons ?? 0, p.daemons),
      load1: Math.max(seen?.load1 ?? 0, p.load1),
      loaded: p.loaded ?? seen?.loaded ?? null,
    });
  }
  return [...rows.entries()].sort(([a], [b]) => a - b).map(([, p]) => p);
}

export interface InterferenceRow {
  event: string;
  windows: number;
  calls: number;
  p50: number | null;
  p99: number | null;
}

/**
 * Pure: what one workspace's heavy work costs the others. Steady answers of the new
 * binary in the `windowS` after each event of a kind, from repositories other than the
 * event's own, beside those outside every window. A kill or an upgrade has no own
 * repository: every workspace reloads, so its window is everyone's.
 */
export function interference(m: SoakMeasure, windowS: number): InterferenceRow[] {
  const steady = m.samples.filter((s) => s.kind === 'steady' && s.binary === 'new');
  const inside = (e: EventRecord, s: Sample) =>
    s.atS >= e.atS && s.atS <= e.atS + windowS && s.repo !== e.repo;
  const kinds = [...new Set(m.events.map((e) => e.kind))];
  const rows = kinds.map((kind) => {
    const events = m.events.filter((e) => e.kind === kind);
    const values = steady.filter((s) => events.some((e) => inside(e, s))).map((s) => s.ms);
    return { event: kind, windows: events.length, calls: values.length, ...stat(values) };
  });
  const quiet = steady.filter(
    (s) => !m.events.some((e) => s.atS >= e.atS && s.atS <= e.atS + windowS),
  );
  rows.push({
    event: 'none (quiet)',
    windows: 0,
    calls: quiet.length,
    ...stat(quiet.map((s) => s.ms)),
  });
  // The first repository's agents flood in alternate windows: the others, in each kind.
  const busy = m.repos[0]?.label;
  for (const on of [true, false]) {
    const values = quiet.filter((s) => s.repo !== busy && aggressive(s.atS * 1000) === on);
    rows.push({
      event: `none, neighbour ${on ? 'aggressive' : 'ordinary'}`,
      windows: 0,
      calls: values.length,
      ...stat(values.map((s) => s.ms)),
    });
  }
  return rows.map(({ event, windows, calls, p50, p99 }) => ({ event, windows, calls, p50, p99 }));
}

const add = (name: string, pass: boolean, detail: string): Check => ({
  name,
  verdict: pass ? 'pass' : 'fail',
  detail,
});
const gap = (name: string, detail: string): Check => ({ name, verdict: 'gap', detail });
const some = (list: string[], otherwise: string) =>
  list.length ? `${list.length}: ${list.slice(0, 3).join('; ')}` : otherwise;

/** Pure: what a daemon owes every workspace across a long, eventful run. */
export function soakChecks(m: SoakMeasure): Check[] {
  const kills = m.events.filter((e) => e.kind === 'daemon-kill');
  const switches = m.events.filter((e) => e.kind === 'branch-switch');
  const endS = m.minutes * 60;
  const timeoutS = CALL_TIMEOUT_MS / 1000;
  // Each kill in its own interval, up to the next kill: a repository that asked in it, with
  // time left for its call to time out, owes an answer in it. One idle throughout does not.
  // The request must be sent in it too: an answer sent before the kill may be read after it.
  const unserved = kills.flatMap((k) => {
    const until = kills.find((n) => n.atS > k.atS)?.atS ?? endS;
    return m.askedAfterKill
      .filter((a) => a.killS === k.atS && a.atS <= until - timeoutS)
      .filter((a) => !m.samples.some((s) => s.repo === a.repo && s.sentS > k.atS && s.atS <= until))
      .map((a) => `${a.repo} after the kill at ${k.atS.toFixed(0)} s`);
  });
  const killed = `${kills.length} of ${m.planned.kills} planned kills ran`;
  // A call the run's end cut before it could time out is not owed; one stuck longer is.
  const stuck = m.incomplete.filter((x) => x.askedS <= endS - timeoutS);
  const cut = m.incomplete.length - stuck.length;
  const offloaded = m.idles.filter((i) => i.offloaded).length;
  const checks = [
    add(
      'every call answered',
      m.errors.length === 0 && stuck.length === 0,
      some(
        [
          ...m.errors,
          ...stuck.map(
            (x) =>
              `${x.repo}: ${x.detail} still ${x.why} since ${x.askedS.toFixed(0)} s when the run ended`,
          ),
        ],
        `${m.samples.length} calls; asked again after ` +
          `${m.retried.filter((r) => r.why === 'partial').length} partial and ` +
          `${m.retried.filter((r) => r.why === 'loading').length} still-loading answers` +
          (cut > 0 ? `; ${cut} cut short by the end of the run` : ''),
      ),
    ),
    // The old binary is the release the run upgrades from: what it misses is reported, not judged.
    add(
      'no stale answer',
      m.stale.every((x) => x.binary === 'old'),
      some(
        m.stale.map((x) => `${x.binary} ${x.repo}: ${x.query} at ${x.atS.toFixed(0)} s`),
        'every written definition found',
      ),
    ),
    add('no session lost', m.losses.length === 0, some(m.losses, 'none')),
    add(
      'every kill recovered, every repository served after it',
      kills.length === m.planned.kills &&
        kills.length > 0 &&
        kills.every((k) => k.ok) &&
        unserved.length === 0,
      kills.length !== m.planned.kills || kills.length === 0
        ? killed
        : some(
            unserved,
            `${kills.length} kills, ${m.samples.filter((s) => s.kind === 'after-kill').length} answers around them`,
          ),
    ),
    m.idles.length === 0
      ? gap('idle workspaces offloaded and reloaded', 'no idle period ended in the run')
      : add(
          'idle workspaces offloaded and reloaded',
          offloaded > 0 && m.samples.some((s) => s.kind === 'after-offload'),
          `${offloaded} of ${m.idles.length} idle periods ended offloaded`,
        ),
    m.planned.switches === 0
      ? gap(
          'every branch switch settled',
          'no repository that never idles has history to switch to',
        )
      : add(
          'every branch switch settled',
          switches.length === m.planned.switches && switches.every((e) => e.ok),
          some(
            switches.filter((e) => !e.ok).map((e) => `${e.repo}: ${e.detail}`),
            `${switches.length} of ${m.planned.switches} planned switches`,
          ),
        ),
    add('a daemon serves at the end', m.lastPid !== null, `pid ${m.lastPid ?? 'none'}`),
    add(
      'what was saved is gone on from',
      m.refused === 0,
      m.refused === 0 ? 'always' : `${m.refused} times not: the daemon's log beside this says why`,
    ),
  ];
  const u = m.upgrade;
  if (u === null) checks.push(gap('upgrade with live sessions', 'no --upgrade-from binary'));
  else
    checks.push(
      add(
        'upgrade with live sessions',
        u.oldAnsweredAfter > 0 &&
          u.oldExitMs !== null &&
          u.overlapMs !== null &&
          u.to !== null &&
          u.to !== u.from,
        `${u.from} → ${u.to ?? 'none'}; old sessions answered ${u.oldAnsweredAfter} calls after it; ` +
          `a workspace the old daemon still wrote was complete in the new one ${ms(u.overlapMs)} after it; ` +
          `old daemon exited ${u.oldExitMs === null ? 'never' : `${(u.oldExitMs / 1000).toFixed(1)} s`} after its last session`,
      ),
    );
  const w = m.watchLimit;
  if (w === null || typeof w === 'string')
    checks.push(gap('watch limit exhausted', w ?? 'no --watch-limit'));
  else if (w.failure !== null) checks.push(add('watch limit exhausted', false, w.failure));
  else
    checks.push(
      add(
        'watch limit exhausted',
        w.alive && w.degraded && w.watchedMs !== null && w.unwatchedMs !== null,
        `limit ${w.limit}: ${w.degraded ? 'degraded' : 'NOT degraded'}; an edit answered after ` +
          `${ms(w.watchedMs)} watched, ${ms(w.unwatchedMs)} unwatched`,
      ),
    );
  return checks;
}

/** Pure: the whole report as markdown — what the results doc quotes. */
export function soakMarkdown(m: SoakMeasure): string {
  const out: string[] = [];
  out.push(
    `**Per repository** (steady answers of the new binary; reload: first answer after an idle offload; ` +
      `recovery: first answer after a kill, on the same session; switch: branch switch → settled)\n`,
    markdownTable(
      [
        'repository',
        'files',
        'calls',
        'p50',
        'p99',
        'max',
        'reload p50',
        'reload max',
        'recovery max',
        'switch settle max',
      ],
      repoRows(m).map((r) => [
        r.repo,
        r.files,
        r.calls,
        ms(r.p50),
        ms(r.p99),
        ms(r.max),
        ms(r.reloadP50),
        ms(r.reloadMax),
        ms(r.recoveryMax),
        ms(r.switchSettleMax),
      ]),
    ),
    '\n**Daemon memory** (highest reading per slice; RSS and anonymous summed over live daemons)\n',
    markdownTable(
      ['until', 'RSS MiB', 'anon MiB', 'daemons', 'loaded workspaces', 'host load'],
      memoryRows(m.memory, 15).map((p) => [
        `${(p.atS / 60).toFixed(0)} min`,
        (p.rssKib / 1024).toFixed(0),
        (p.anonKib / 1024).toFixed(0),
        p.daemons,
        p.loaded ?? '-',
        p.load1.toFixed(1),
      ]),
    ),
    '\n**Interference** (steady answers of other repositories in the 60 s after each event)\n',
    markdownTable(
      ['after', 'events', 'calls', 'p50', 'p99'],
      interference(m, 60).map((r) => [r.event, r.windows, r.calls, ms(r.p50), ms(r.p99)]),
    ),
    '\n**Events**\n',
    markdownTable(
      ['at', 'event', 'repository', 'took', 'ok', 'detail'],
      m.events.map((e) => [
        `${(e.atS / 60).toFixed(1)} min`,
        e.kind,
        e.repo ?? '-',
        ms(e.ms),
        e.ok,
        e.detail,
      ]),
    ),
    '\n**Checks**\n',
    markdownTable(
      ['check', 'verdict', 'detail'],
      soakChecks(m).map((c) => [c.name, c.verdict, c.detail]),
    ),
  );
  return `${out.join('\n')}\n`;
}

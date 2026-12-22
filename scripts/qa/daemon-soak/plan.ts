/**
 * The daemon soak's plan, pure: what a repository is called in the report, when each
 * scenario fires, which repositories go idle and when. No I/O: every function here is
 * unit-tested (plan.test.ts).
 */
import { QaError } from '../lib/stats.ts';

/** File extension → the language a repository is labelled by. Config and prose do not count. */
const LANGUAGES: Record<string, string> = {
  ts: 'typescript',
  tsx: 'typescript',
  mts: 'typescript',
  js: 'javascript',
  jsx: 'javascript',
  mjs: 'javascript',
  rb: 'ruby',
  erb: 'ruby',
  py: 'python',
  rs: 'rust',
  go: 'go',
  c: 'c',
  h: 'cpp',
  cc: 'cpp',
  cpp: 'cpp',
  hpp: 'cpp',
  ex: 'elixir',
  exs: 'elixir',
  java: 'java',
  kt: 'kotlin',
  swift: 'swift',
  php: 'php',
  cs: 'csharp',
  lua: 'lua',
};

/** How long an agent waits for one answer; a call cut sooner by the run's end or a kill is not owed one. */
export const CALL_TIMEOUT_MS = 60_000;

/**
 * Pure: refuses, before any clone or process, a run whose verdicts could not mean
 * anything. Memory, load and the kill's identity check read /proc; the idle cohort is
 * every second repository, so one repository has none to offload; and the watch-limit
 * phase maps the caller's ids beside root's in a user namespace, which root's own
 * would duplicate.
 */
export function refuseUnsupported(o: {
  platform: string;
  repos: number;
  uid: number | null;
  watchLimit: boolean;
}): void {
  if (o.platform !== 'linux')
    throw new QaError(
      `daemon-soak runs on Linux only (it reads /proc for memory, load and the daemon it kills); this host is ${o.platform}`,
    );
  if (o.repos < 2)
    throw new QaError(
      `daemon-soak needs at least two repositories: every second one is the idle cohort the offload check measures; got ${o.repos}`,
    );
  if (o.watchLimit && o.uid === 0)
    throw new QaError(
      '--watch-limit cannot run as root: its user namespace maps root and the caller separately (fix: run as an ordinary user with passwordless sudo)',
    );
}

/**
 * Pure: whether a kill explains a session lost at `atMs`: one at or after `sinceMs`, when
 * the session's last answered call was sent (else when it opened). A session answered
 * after a kill runs on the daemon that came back; that kill is not what ended it.
 */
export const killBetween = (killsMs: number[], sinceMs: number, atMs: number): boolean =>
  killsMs.some((k) => k >= sinceMs && k <= atMs);

export type SizeClass = 'small' | 'medium' | 'large';

export interface RepoClass {
  language: string;
  size: SizeClass;
  files: number;
}

/** Pure: a repository's dominant language and size class from its tracked paths. */
export function classify(paths: string[]): RepoClass {
  const counts = new Map<string, number>();
  for (const path of paths) {
    const ext = /\.([A-Za-z0-9]+)$/.exec(path)?.[1]?.toLowerCase();
    const language = ext === undefined ? undefined : LANGUAGES[ext];
    if (language) counts.set(language, (counts.get(language) ?? 0) + 1);
  }
  // Ties go to the name, so a classification never depends on the order of the listing.
  const [language = 'markdown'] =
    [...counts.entries()].sort(([a, x], [b, y]) => y - x || a.localeCompare(b))[0] ?? [];
  const files = paths.length;
  const size: SizeClass = files < 500 ? 'small' : files < 5000 ? 'medium' : 'large';
  return { language, size, files };
}

/**
 * Pure: report labels, `<language>-<size>` with `-2`, `-3` on repeats. The committed
 * results never name a repository: some are private, and the class is what the numbers
 * are about.
 */
export function labels(classes: RepoClass[]): string[] {
  const seen = new Map<string, number>();
  return classes.map(({ language, size }) => {
    const base = `${language}-${size}`;
    const n = (seen.get(base) ?? 0) + 1;
    seen.set(base, n);
    return n === 1 ? base : `${base}-${n}`;
  });
}

export type EventKind = 'upgrade' | 'daemon-kill' | 'branch-switch';

export interface PlannedEvent {
  kind: EventKind;
  atMs: number;
  /** The repository a branch switch happens in. */
  repo?: number;
}

export interface PlanOptions {
  minutes: number;
  repos: number;
  upgrade: boolean;
  /** Repositories whose history allows a switch (one commit only: none to go to). */
  switchable: number[];
  switchEveryMs: number;
}

/** Fractions of the run: the upgrade early (most of the run is the new binary), two kills. */
const UPGRADE_AT = 0.08;
const KILLS_AT = [0.35, 0.7];
/** A branch switch this close to a kill or the upgrade moves: each event's numbers are its own. */
export const QUIET_MS = 45_000;

/** Pure: every scenario event of a run, in time order. */
export function schedule(o: PlanOptions): PlannedEvent[] {
  const total = o.minutes * 60_000;
  if (!(total > 0)) throw new QaError(`daemon-soak minutes must be > 0, got ${o.minutes}`);
  const fixed: PlannedEvent[] = KILLS_AT.map((f) => ({ kind: 'daemon-kill', atMs: f * total }));
  if (o.upgrade) fixed.unshift({ kind: 'upgrade', atMs: UPGRADE_AT * total });
  const clear = (at: number) => fixed.every((e) => Math.abs(e.atMs - at) >= QUIET_MS);
  const switches: PlannedEvent[] = [];
  const first = Math.max((UPGRADE_AT + 0.02) * total, o.switchEveryMs);
  for (
    let at = first, k = 0;
    at < total - QUIET_MS && o.switchable.length > 0;
    at += o.switchEveryMs
  ) {
    let when = at;
    while (!clear(when)) when += QUIET_MS / 3;
    if (when >= total - QUIET_MS) break;
    switches.push({
      kind: 'branch-switch',
      atMs: when,
      repo: o.switchable[k++ % o.switchable.length] as number,
    });
  }
  return [...fixed, ...switches].sort((a, b) => a.atMs - b.atMs);
}

export interface IdleCycle {
  activeMs: number;
  idleMs: number;
}

/**
 * Pure: the idle cohort — every second repository — works for `activeMs`, then goes
 * quiet for `idleMs` (longer than the daemon's idle offload), and asks again. Offsets
 * spread the cohort so its reloads do not all land in one second. The rest never pause.
 */
export function isIdle(repo: number, atMs: number, cycle: IdleCycle): boolean {
  if (repo % 2 === 0) return false;
  const period = cycle.activeMs + cycle.idleMs;
  const phase = (atMs + repo * 37_000) % period;
  return phase >= cycle.activeMs;
}

/** What the first answer after an event measures; `steady` is every other answer. */
export type SampleKind =
  | 'steady'
  | 'old-daemon'
  | 'after-upgrade'
  | 'after-kill'
  | 'after-offload'
  | 'after-switch';

/**
 * Pure: whether the first repository's agents are the aggressive neighbour at `atMs`:
 * no think time in alternate 5-minute windows, an ordinary agent's in the others. The
 * other workspaces' latency in the two kinds of window is the fairness evidence.
 */
export const aggressive = (atMs: number) => Math.floor(atMs / 300_000) % 2 === 0;

/**
 * Pure: the wait an answer asks for, under the tool contract (docs/engine/mcp.md): a
 * workspace still loading answers an error with `retry: after N s, same call`; an answer
 * the deadline cut short is `status: partial` with `retry_after: Ns`. Null: final.
 */
export function retryAfter(text: string): { why: 'loading' | 'partial'; seconds: number } | null {
  const loading = /^retry: after (\d+)s, same call$/m.exec(text);
  if (loading) return { why: 'loading', seconds: Number(loading[1]) };
  const partial = /^retry_after: (\d+)s$/m.exec(text);
  if (partial && /^status: partial$/m.test(text))
    return { why: 'partial', seconds: Number(partial[1]) };
  return null;
}

/**
 * Pure: how long to wait, ms, before the call is asked again; null when the run ends first:
 * the call stays incomplete then, and nothing is asked once the run is over.
 */
export function waitToAskAgain(seconds: number, nowMs: number, deadlineMs: number): number | null {
  const ms = seconds * 1000;
  return nowMs + ms < deadlineMs ? ms : null;
}

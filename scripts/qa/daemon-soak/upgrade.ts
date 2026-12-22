/**
 * The upgrade with sessions live. The new binary replaces the old one at the install
 * path; agents keep asking on their old sessions, then restart them, and the first new
 * session makes the old daemon hand off. One old session lingers, as an editor left open
 * does: it keeps the old daemon writing its workspace, in the old cache format, while the
 * new daemon must still index that workspace for its own sessions.
 */
import { QaError } from '../lib/stats.ts';
import { resultOf, textOf } from '../mcp/shapes.ts';
import { close, open, type RunState, type Session } from './agents.ts';
import { parseVersion, parseWorkspaces } from './daemon.ts';
import type { SoakRepo } from './repos.ts';
import type { EventRecord, SoakMeasure } from './verdicts.ts';

export const UPGRADE = {
  /** The lingering session asks this often: its workspace stays in use, so the old daemon keeps writing it. */
  askEveryMs: 30_000,
  /** Under the first kill (35 % of an hour): the overlap is measured on one new daemon. */
  overlapCapMs: 900_000,
  oldExitCapMs: 120_000,
} as const;

export interface Lingering {
  session: Session;
  repo: SoakRepo;
}

const now = (s: RunState) => performance.now() - s.started;

/** Whether `session` answered a search in time, not an error: false once it is lost. */
async function answers(session: Session, repo: SoakRepo, timeoutMs = 60_000): Promise<boolean> {
  const r = await session.client.request(
    'tools/call',
    { name: 'search', arguments: { query: repo.names[0] ?? 'main' } },
    timeoutMs,
  );
  const result = resultOf(r.msg);
  return result !== null && !/^status: error$/m.test(textOf(result));
}

/** What the lingering session's own daemon is to its workspace's cache; null: no answer. */
async function roleOfOld(l: Lingering, timeoutMs: number): Promise<string | null> {
  // Asked through the session: the control socket is the new daemon's by now.
  const r = await l.session.client.request(
    'tools/call',
    { name: 'status', arguments: {} },
    timeoutMs,
  );
  const rows = parseWorkspaces(textOf(resultOf(r.msg)));
  return rows.find((w) => w.root === l.repo.root)?.role ?? null;
}

/** Before the run: an old session on the largest repository that never idles. */
export async function linger(s: RunState, repos: SoakRepo[]): Promise<Lingering> {
  const active = repos.filter((r) => r.index % 2 === 0);
  const repo = active.reduce((a, b) => (b.files > a.files ? b : a));
  const session = await open(s, repo);
  if (await answers(session, repo)) return { session, repo };
  await session.client[Symbol.asyncDispose]();
  throw new QaError(
    `the lingering old session on ${repo.label} did not answer a search before the run: ` +
      `the upgrade overlap could not be measured (stderr: ${session.client.stderr.slice(0, 200) || 'none'})`,
  );
}

/**
 * Until the new daemon (its `version`) holds all of the lingering workspace, as a reader of
 * the cache the old daemon still writes: that is the overlap, and each side says its own
 * role. The lingering session must answer at every ask and say its daemon's role when the
 * new one is complete; the overlap is known when both have. Null past the cap, a reply after
 * it included, or once either does not hold.
 */
export async function overlap(
  s: RunState,
  version: string,
  l: Lingering,
  clock = () => performance.now(),
): Promise<number | null> {
  const started = clock();
  const left = () => UPGRADE.overlapCapMs - (clock() - started);
  let asked = Number.NEGATIVE_INFINITY;
  while (left() > 0 && !s.stop.signal.aborted) {
    if (clock() - asked >= UPGRADE.askEveryMs) {
      asked = clock();
      if (!(await answers(l.session, l.repo, Math.min(60_000, left())))) return null;
    }
    const status = await s.daemon.control('status');
    const row = parseWorkspaces(status).find((w) => w.root === l.repo.root);
    if (parseVersion(status) === version && row?.state === 'warm' && row.pending === 0) {
      if (row.role !== 'reader') return null;
      const old = await roleOfOld(l, Math.min(60_000, left()));
      return old === 'writer' && left() > 0 ? now(s) - (s.upgradeAt ?? 0) : null;
    }
    await Bun.sleep(2000);
  }
  return null;
}

/** Pure: what is left of the old daemon's exit allowance at `nowMs`, counted from the last old session's close. */
export const oldExitBudget = (lastCloseMs: number, nowMs: number): number =>
  Math.max(0, UPGRADE.oldExitCapMs - (nowMs - lastCloseMs));

export async function upgrade(
  s: RunState,
  bin: string,
  version: string,
  lingering: Lingering | null,
): Promise<EventRecord> {
  const atS = now(s) / 1000;
  const oldPid = await s.daemon.pid();
  s.daemon.install(bin);
  s.binary = 'new';
  s.upgradeAt = now(s);
  const overlapMs = lingering === null ? null : await overlap(s, version, lingering);
  if (lingering !== null) await close(s, lingering.session);
  while (s.lastOldClose === null && performance.now() < s.deadline) await Bun.sleep(200);
  const lastClose = s.lastOldClose;
  const gone =
    oldPid === null || lastClose === null
      ? null
      : await s.daemon.gone(oldPid, oldExitBudget(lastClose, now(s)));
  const oldExitMs = gone === null || lastClose === null ? null : Math.max(0, now(s) - lastClose);
  const to = parseVersion(await s.daemon.control('status'));
  const before = s.m.upgrade as NonNullable<SoakMeasure['upgrade']>;
  s.m.upgrade = { ...before, to, oldExitMs, overlapMs };
  return {
    kind: 'upgrade',
    atS,
    ms: gone === null ? null : now(s) - (s.upgradeAt ?? 0),
    ok: gone !== null && to !== null,
    detail: `${before.from} pid ${oldPid ?? 'none'} → ${to ?? 'none'}`,
  };
}

/**
 * A simulated coding agent on one repository: it writes definitions and asks for them in
 * the next call (every answer is a freshness check), asks about what the repository
 * defines, goes quiet when its cohort idles, and comes back after whatever the run did to
 * its daemon meanwhile — a kill, an upgrade, a branch switch, an offload.
 */
import { McpClient } from '../mcp/client.ts';
import { resultOf, textOf } from '../mcp/shapes.ts';
import { mulberry32 } from '../soak.ts';
import type { SoakDaemon } from './daemon.ts';
import { parseWorkspaces } from './daemon.ts';
import {
  aggressive,
  CALL_TIMEOUT_MS,
  type IdleCycle,
  isIdle,
  killBetween,
  retryAfter,
  type SampleKind,
  waitToAskAgain,
} from './plan.ts';
import { foundMarker, markerFile, type SoakRepo, writeIn } from './repos.ts';
import type { Incomplete, SoakMeasure } from './verdicts.ts';

export const AGENT = {
  thinkMs: 1500,
  maxWrites: 3,
  callTimeoutMs: CALL_TIMEOUT_MS,
  /** After the upgrade an old session keeps working this long before its agent restarts it. */
  rollAfterMs: 20_000,
  rollStaggerMs: 2_000,
} as const;

/** What the run tells its agents; the driver writes it, agents read it. */
export interface RunState {
  scratch: string;
  daemon: SoakDaemon;
  m: SoakMeasure;
  started: number;
  deadline: number;
  /** Aborted when a part of the run failed: what is planned from there on is not done. */
  stop: AbortController;
  cycle: IdleCycle;
  /** Run times (ms since start) of every kill so far. */
  kills: number[];
  upgradeAt: number | null;
  /** Sessions opened from here on run the new binary. */
  binary: 'old' | 'new';
  /** Per repository index: when its branch last switched. */
  switchedAt: Map<number, number>;
  /** Old-binary sessions still open after the upgrade, and when the last one closed. */
  oldSessions: number;
  lastOldClose: number | null;
}

export interface Session {
  client: McpClient;
  /** When its last answered call was sent, else when it opened: a kill after this ended its daemon. */
  since: number;
  binary: 'old' | 'new';
}

/** What a scenario asks of a session (a test's answers from a function: fake-session.ts). */
export type Asks = Pick<McpClient, 'request' | 'open'>;

const now = (s: RunState) => performance.now() - s.started;

/** A client of the run: once that is stopped, its calls in flight end at once, unanswered. */
export function connect(s: RunState, root: string): McpClient {
  const client = new McpClient([s.daemon.bin, 'serve', '--mcp'], root, s.daemon.env);
  s.stop.signal.addEventListener('abort', () => client.abandon());
  return client;
}

export async function open(s: RunState, repo: SoakRepo): Promise<Session> {
  const binary = s.binary;
  const client = connect(s, repo.root);
  const openedAt = now(s);
  const hello = await client.request(
    'initialize',
    {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'qa-daemon-soak', version: '0' },
    },
    AGENT.callTimeoutMs,
  );
  if (hello.msg !== null) client.notify('notifications/initialized');
  if (binary === 'old') s.oldSessions++;
  return { client, since: openedAt, binary };
}

/** The session is gone, closed or lost: the old-binary count the upgrade waits on goes down. */
function forget(s: RunState, session: Session): void {
  if (session.binary !== 'old') return;
  s.oldSessions--;
  if (s.upgradeAt !== null && s.oldSessions === 0) s.lastOldClose = now(s);
}

export async function close(s: RunState, session: Session): Promise<void> {
  forget(s, session);
  await session.client.closeAndTimeExit(5_000);
  await session.client[Symbol.asyncDispose]();
}

/**
 * Until the session's workspace has nothing pending: ms, or null past `capMs` or once the
 * session is lost — `last` says which. A closed session answers nothing ever again. A
 * request gets no more than what is left of the cap, and an answer after it does not count.
 * Nothing more is asked once `stop` is aborted.
 */
export async function settle(
  c: Asks,
  capMs: number,
  clock = () => performance.now(),
  stop?: AbortSignal,
): Promise<{ ms: number | null; last: string }> {
  const started = clock();
  let last = 'no answer';
  for (let left = capMs; left > 0 && !stop?.aborted; left = capMs - (clock() - started)) {
    const r = await c.request(
      'tools/call',
      { name: 'settle', arguments: { timeout_ms: Math.floor(Math.min(8000, left)) } },
      Math.min(AGENT.callTimeoutMs, left),
    );
    if (!c.open) return { ms: null, last: 'session lost' };
    const result = resultOf(r.msg);
    if (result !== null)
      last = /^index: .*$/m.exec(textOf(result))?.[0] ?? textOf(result).slice(0, 120);
    const ms = clock() - started;
    if (/pending 0 files/.test(last) && ms <= capMs) return { ms, last };
  }
  return { ms: null, last };
}

/** Notes the first call (or retry) of `repo` since the latest kill: an answer it now owes. */
function owe(s: RunState, repo: SoakRepo, at: number): void {
  const kill = s.kills.at(-1);
  if (kill === undefined) return;
  const killS = kill / 1000;
  if (!s.m.askedAfterKill.some((a) => a.repo === repo.label && a.killS === killS))
    s.m.askedAfterKill.push({ repo: repo.label, killS, atS: at / 1000 });
}

type Asked =
  | { lost: true }
  | { lost: false; ms: number; text: string; ok: boolean; answered: boolean };

async function ask(
  session: Session,
  tool: string,
  query: string,
  timeoutMs: number,
): Promise<Asked> {
  const r = await session.client.request(
    'tools/call',
    { name: tool, arguments: { query } },
    timeoutMs,
  );
  session.client.received.length = 0;
  if (r.msg === null && !session.client.open) return { lost: true };
  const result = resultOf(r.msg);
  const text = result === null ? '' : textOf(result);
  return {
    lost: false,
    ms: r.ms,
    text,
    ok: result !== null && !/^status: error$/m.test(text),
    answered: result !== null,
  };
}

/** Whether the daemon has `root` offloaded right now (control status: no use of the workspace). */
async function offloaded(s: RunState, root: string): Promise<boolean> {
  const rows = parseWorkspaces(await s.daemon.control('status'));
  return rows.some((w) => w.root === root && w.state === 'evicted');
}

export async function agent(s: RunState, repo: SoakRepo, n: number): Promise<void> {
  const rand = mulberry32(0x50a4 + repo.index * 31 + n);
  let session = await open(s, repo);
  let pending: SampleKind | null = null;
  let lostAt: number | null = null;
  let quiet = false;
  let lastAnswer = 0;
  const cut = (why: Incomplete['why'], askedMs: number, detail: string) =>
    s.m.incomplete.push({ repo: repo.label, why, askedS: askedMs / 1000, detail });
  turns: for (let turn = 0; performance.now() < s.deadline; turn++) {
    // An idle agent restarts on the new binary too: the old daemon waits for its last session.
    const roll =
      s.upgradeAt === null
        ? null
        : s.upgradeAt + AGENT.rollAfterMs + repo.index * AGENT.rollStaggerMs;
    if (session.binary === 'old' && roll !== null && now(s) >= roll) {
      await close(s, session);
      session = await open(s, repo);
      pending = 'after-upgrade';
    }
    if (isIdle(repo.index, now(s), s.cycle)) {
      quiet = true;
      await Bun.sleep(1000);
      turn--;
      continue;
    }
    if (quiet) {
      quiet = false;
      const was = session.client.open && (await offloaded(s, repo.root));
      s.m.idles.push({ repo: repo.label, offloaded: was });
      if (was) pending = 'after-offload';
    }
    if ((s.switchedAt.get(repo.index) ?? -1) > lastAnswer) pending ??= 'after-switch';

    const names: string[] = [];
    const written = new Map<string, string>();
    if (turn % 3 === 0) {
      const writes = 1 + Math.floor(rand() * AGENT.maxWrites);
      for (let w = 0; w < writes; w++) {
        const name = `soak_r${repo.index}a${n}t${turn}w${w}`;
        const file = markerFile(repo.language, n, w, name);
        writeIn(s.scratch, repo.root, file.path, file.text);
        names.push(name);
        written.set(name, file.path);
      }
    }
    const known = repo.names[Math.floor(rand() * repo.names.length)] ?? 'main';
    // The old binary is only asked what every version answers.
    const tool = names.length || turn % 3 === 1 || session.binary === 'old' ? 'search' : 'explore';
    for (const query of names.length ? names.toReversed() : [known]) {
      let asked = now(s);
      let retries = 0;
      let told: 'loading' | 'partial' | null = null;
      for (;;) {
        // The run is over: nothing is asked any more, and a call told to wait stays incomplete.
        if (performance.now() >= s.deadline) {
          if (told !== null) cut(told, asked, `${tool} ${query}`);
          break turns;
        }
        const sent = now(s);
        owe(s, repo, sent);
        const left = s.deadline - performance.now();
        const r = await ask(session, tool, query, Math.min(AGENT.callTimeoutMs, left));
        if (r.lost) {
          const at = now(s);
          if (!killBetween(s.kills, session.since, at))
            s.m.unexplainedLosses.push(
              `${repo.label}: session ended at ${(at / 1000).toFixed(0)} s`,
            );
          forget(s, session);
          await session.client[Symbol.asyncDispose]();
          // A session lost again before answering: a daemon that cannot come back. Report, pace, go on.
          if (lostAt !== null) await Bun.sleep(1000);
          if (performance.now() > s.deadline) return;
          told = null;
          lostAt ??= at;
          session = await open(s, repo);
          pending = 'after-kill';
          asked = now(s);
          continue;
        }
        // An answer, even an error, says the daemon lived when the call was sent.
        if (r.answered) session.since = sent;
        const retry = retryAfter(r.text);
        // Too late to be a sample, whatever it says: the run it would speak of is over. A timer
        // may fire a little early, so a call that had only the rest of the run needs no clock.
        const ranOut = !r.answered && left <= AGENT.callTimeoutMs;
        if (ranOut || performance.now() >= s.deadline) {
          cut(retry?.why ?? 'unanswered', asked, `${tool} ${query}`);
          break turns;
        }
        // The contract: still loading, or partial, says when to ask again. An agent does.
        if (retry !== null) {
          const wait = waitToAskAgain(retry.seconds, performance.now(), s.deadline);
          // Out of time to ask again: an incomplete call, never a sample of a complete one.
          if (wait === null) {
            cut(retry.why, asked, `${tool} ${query}`);
            break turns;
          }
          told = retry.why;
          s.m.retried.push({ repo: repo.label, why: retry.why });
          retries++;
          await Bun.sleep(wait);
          continue;
        }
        const at = now(s);
        if (!r.ok)
          s.m.errors.push(
            `${repo.label}: ${tool} ${query}: ${r.text.slice(0, 160) || 'no answer'}`,
          );
        else {
          const binary = session.binary;
          // Until the complete answer: retries and their waits included.
          const ms = retries > 0 ? at - asked : r.ms;
          s.m.samples.push({
            repo: repo.label,
            sentS: sent / 1000,
            atS: at / 1000,
            ms,
            tool,
            kind: pending ?? 'steady',
            binary,
            retries,
          });
          const path = written.get(query);
          if (path !== undefined && !foundMarker(r.text, query, path))
            s.m.stale.push({
              repo: repo.label,
              query,
              binary,
              atS: at / 1000,
              answer: r.text.split('\n').slice(0, 4).join(' / '),
            });
          if (lostAt !== null) s.m.recoveries.push({ repo: repo.label, ms: at - lostAt });
        }
        pending = null;
        lostAt = null;
        lastAnswer = at;
        break;
      }
    }
    // The first repository's agents are the aggressive neighbour every other workspace
    // shares the daemon with, in alternate windows (the fairness question, ADR 0023).
    if (repo.index !== 0 || !aggressive(now(s))) await Bun.sleep(rand() * AGENT.thinkMs);
  }
  await close(s, session);
}

/**
 * The second day as an agent has it: one daemon that goes on while files are edited and pulled, on
 * what `ulsp sync` saved before it. The first change is asked for at once, so the question takes it
 * in; the others are left alone for longer than the debouncer waits, so the watcher has.
 *
 * The daemon is the run's own (its cache, its socket), and it is gone when this returns: what it
 * says it has is in the cache, for `ulsp sync` to find nothing more in and `ulsp export` to read.
 */
import { existsSync, mkdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { settle } from './daemon-soak/agents.ts';
import { parsePid } from './daemon-soak/daemon.ts';
import { type Ctx, refusals } from './lib/ulsp.ts';
import { McpClient } from './mcp/client.ts';

/** Longer than the 2.5 s of quiet after which a change is taken in (engine/watch/debounce.hpp). */
const LEFT_ALONE_MS = 4000;

/** `ulsp daemon stop` answers once it is on its way: until then the daemon may still be saving. */
async function gone(pid: number, limitMs: number): Promise<boolean> {
  const until = performance.now() + limitMs;
  const runs = () => {
    try {
      return process.kill(pid, 0);
    } catch {
      return false;
    }
  };
  while (runs()) {
    if (performance.now() > until) return false;
    await Bun.sleep(20);
  }
  return true;
}

/** What the log of a daemon says went wrong. It has a line for the start, or it is not that log. */
export function logSays(file: string): string[] {
  const text = existsSync(file) ? readFileSync(file, 'utf8') : '';
  return text === '' ? [`the daemon wrote no log to ${file}`] : refusals(text);
}

/** What was wrong, or null. */
export async function served(
  ctx: Ctx,
  changes: Array<() => Promise<unknown>>,
): Promise<string | null> {
  const runtime = join(ctx.scratch, 'run');
  mkdirSync(runtime, { mode: 0o700 });
  const env = { XDG_CACHE_HOME: ctx.cacheHome, XDG_RUNTIME_DIR: runtime };
  const daemon = (verb: string) =>
    run([ctx.bin, 'daemon', verb], ctx.scratch, { ...process.env, ...env });
  const wrong: string[] = [];
  let pid: number | null = null;
  try {
    await using session = new McpClient([ctx.bin, 'serve', '--mcp'], ctx.root, env);
    const hello = await session.request('initialize', {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'qa-pull', version: '0' },
    });
    if (hello.msg === null) {
      await session.closeAndTimeExit(5000); // its last words are read to the end
      return `initialize was not answered: ${session.stderr.trim() || 'it said nothing'}`;
    }
    session.notify('notifications/initialized');
    const settled = async (after: string) => {
      const { ms, last } = await settle(session, ctx.timeoutMs);
      if (ms === null) wrong.push(`not settled ${after}: ${last}`);
    };
    await settled('at the start');
    pid = parsePid((await daemon('stats')).stdout);
    if (pid === null) wrong.push('no daemon served the session');
    for (const [i, change] of changes.entries()) {
      await change();
      if (i > 0) await Bun.sleep(LEFT_ALONE_MS);
      await settled(`after change ${i + 1}`);
    }
  } finally {
    const stopped = await daemon('stop');
    if (stopped.code !== 0) wrong.push(`the daemon did not stop: ${stopped.stderr.trim()}`);
    else if (pid !== null && !(await gone(pid, ctx.timeoutMs)))
      wrong.push(`the daemon, pid ${pid}, still runs after its stop`);
  }
  wrong.push(...logSays(join(ctx.cacheHome, 'ulsp/daemon.log')));
  return wrong[0] ?? null;
}

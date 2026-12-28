/**
 * The `ulsp` CLI as QA drives it: always `--json`, always against a scratch copy,
 * always with the engine cache redirected into the scratch dir.
 * The envelope and exit codes are docs/engine/cli.md's contract.
 */
import { type Timed, timed } from './proc.ts';

export type Status = 'ok' | 'false' | 'usage' | 'unusable' | 'error';

export interface Envelope {
  status: Status;
  summary: string;
  /** Differs per verb; read it through `at()`. */
  data: Record<string, unknown>;
  next: string[];
}

/** docs/engine/cli.md exit-code table. */
export const EXIT_FOR: Record<Status, number> = {
  ok: 0,
  false: 1,
  usage: 2,
  unusable: 3,
  error: 4,
};

export interface Ctx {
  bin: string;
  /** The scratch copy the engine indexes. */
  root: string;
  /** XDG_CACHE_HOME for the engine. */
  cacheHome: string;
  scratch: string;
  timeoutMs: number;
}

export interface Call {
  verb: string;
  timed: Timed;
  envelope: Envelope | null;
  /** Why this call is a defect, or null. */
  problem: string | null;
}

const INDEX_VERBS = new Set(['init', 'sync', 'settle', 'status', 'doctor', 'cycles']);

export function argvFor(ctx: Pick<Ctx, 'bin' | 'root'>, verb: string, args: string[]): string[] {
  // Lifecycle verbs take the workspace as a positional; questions take --root.
  return INDEX_VERBS.has(verb)
    ? [ctx.bin, verb, '--json', ...args, ctx.root]
    : [ctx.bin, verb, '--json', '--root', ctx.root, ...args];
}

export function parseEnvelope(stdout: string): Envelope | null {
  try {
    const v = JSON.parse(stdout);
    if (typeof v?.status !== 'string' || typeof v?.summary !== 'string') return null;
    return v as Envelope;
  } catch {
    return null;
  }
}

/**
 * Where an index threw away how its files were resolved: the lines of a log or of an answer that say
 * so. A user has right answers all the same, later, and is told nothing; here it is a defect
 * (`resolved_anew` in docs/engine/cli-json.md; up to 1.4 one of the `problems`).
 */
export const refusals = (text: string): string[] =>
  text.split('\n').filter((line) => line.includes('cached resolutions unusable'));

/**
 * The defect classification of one call. `allowed` lists the statuses that are a
 * legitimate answer here (`false` for "no path", `usage` when bad args are the test).
 */
export function classify(t: Timed, env: Envelope | null, allowed: Status[]): string | null {
  if (t.timedOut) return `timed out after ${Math.round(t.ms)} ms`;
  if (t.signal) return `crashed: ${t.signal}`;
  if (env === null)
    return `exit ${t.code}, stdout is not a --json envelope: ${t.stdout.slice(0, 120)}`;
  if (EXIT_FOR[env.status] !== t.code) {
    return `status "${env.status}" but exit ${t.code} (cli.md maps it to ${EXIT_FOR[env.status]})`;
  }
  if (env.status === 'error') return `internal error: ${env.summary}`;
  if (!allowed.includes(env.status)) return `unexpected status "${env.status}": ${env.summary}`;
  const problems = at(env.data, 'problems');
  const said = [at(env.data, 'resolved_anew'), ...(Array.isArray(problems) ? problems : [])];
  return refusals(said.join('\n'))[0] ?? null;
}

export async function ulsp(
  ctx: Ctx,
  verb: string,
  args: string[] = [],
  allowed: Status[] = ['ok'],
): Promise<Call> {
  const t = await timed(argvFor(ctx, verb, args), {
    env: { XDG_CACHE_HOME: ctx.cacheHome },
    scratch: ctx.scratch,
    timeoutMs: ctx.timeoutMs,
  });
  const envelope = parseEnvelope(t.stdout);
  return { verb, timed: t, envelope, problem: classify(t, envelope, allowed) };
}

/** `at(data, 'index', 'files')` — a nested read that yields undefined instead of throwing. */
export function at(v: unknown, ...keys: string[]): unknown {
  let cur = v;
  for (const k of keys) {
    if (cur === null || typeof cur !== 'object') return undefined;
    cur = (cur as Record<string, unknown>)[k];
  }
  return cur;
}

export const num = (v: unknown): number | null => (typeof v === 'number' ? v : null);
export const list = (v: unknown): Record<string, unknown>[] =>
  Array.isArray(v) ? (v as Record<string, unknown>[]) : [];

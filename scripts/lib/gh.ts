/**
 * GitHub, through the `gh` CLI: it holds the token, these scripts never see one. Every
 * call is injected (`Deps.gh`), so a test answers it with canned JSON and records it.
 * A failure carries gh's own stderr; nothing here swallows it.
 */
import { setTimeout as delay } from 'node:timers/promises';

import { type RunResult, run, shellWord } from './cmd.ts';
import { REPO_ROOT } from './git.ts';

/** Runs `gh <args>`. */
export type Gh = (args: string[]) => Promise<RunResult>;

/** Everything bin/pr does to the world: GitHub, the clock, the terminal. */
export interface Deps {
  gh: Gh;
  sleep(ms: number): Promise<void>;
  now(): number;
  out(line: string): void;
  err(line: string): void;
  /** The checkout whose tmp/locks/ holds `bin/pr reply`'s per-PR lock (tree-lock.ts). */
  lockRoot: string;
  /** Windows has no lock across processes here (tree-lock.ts): `reply` refuses there. */
  platform: NodeJS.Platform;
}

/** What a terminal acts on, newline and tab aside, and what makes it show text in another order. */
const CONTROL = /(?![\n\t])[\p{Cc}\u202a-\u202e\u2066-\u2069]/gu;

/**
 * `text` with each of those as an escape, one that JSON has too. Reviews, titles, the names of checks
 * and logs are the text of others: it could clear a line and write another verdict over it.
 */
export const visible = (text: string) =>
  text.replace(CONTROL, (char) => `\\u${char.charCodeAt(0).toString(16).padStart(4, '0')}`);

export const realDeps: Deps = {
  // From the checkout, so `gh repo view` reads this repository's remote.
  gh: (args) => run(['gh', ...args], REPO_ROOT),
  sleep: (ms) => delay(ms),
  now: () => Date.now(),
  out: (line) => console.log(visible(line)),
  err: (line) => console.error(visible(line)),
  lockRoot: REPO_ROOT,
  platform: process.platform,
};

/** The command as one would retype it; a long value (a query, a reply) shows its start. */
export const describeCall = (args: string[]) =>
  ['gh', ...args.map((arg) => shellWord(arg.length > 70 ? `${arg.slice(0, 67)}...` : arg))].join(
    ' ',
  );

export class GhError extends Error {
  constructor(
    readonly args: string[],
    readonly result: RunResult,
  ) {
    const said = (result.stderr.trim() || result.stdout.trim() || '(no output)').slice(0, 2000);
    super(`${describeCall(args)} exited ${result.code}:\n${said}`);
    this.name = 'GhError';
  }
}

/** A bad answer from GitHub, or a PR that does not allow what was asked. */
export class PrError extends Error {
  override name = 'PrError';
}

/**
 * What GitHub says when it wants us to slow down or is having a bad minute: worth
 * waiting for. Anything else (a bad id, no permission) fails the same way twice.
 */
const RETRYABLE =
  /secondary rate limit|rate limit exceeded|abuse detection|submitted too quickly|RATE_LIMITED|HTTP (429|5\d\d)|something went wrong while executing your query/i;
export const BACKOFF_MS = [10_000, 30_000, 60_000, 120_000];

/**
 * `gh <args>`'s stdout, retried with backoff on a rate limit or a 5xx. A write that
 * failed that way may still have landed: `landed` asks before it is sent again, and
 * when it says so the call is done (undefined).
 */
export async function call(
  deps: Deps,
  args: string[],
  landed?: () => Promise<boolean>,
): Promise<string | undefined> {
  for (let attempt = 0; ; attempt++) {
    const result = await deps.gh(args);
    if (result.code === 0) return result.stdout;
    const wait = BACKOFF_MS[attempt];
    if (wait === undefined || !RETRYABLE.test(`${result.stderr}${result.stdout}`))
      throw new GhError(args, result);
    deps.err(`!  ${new GhError(args, result).message}\n   retrying in ${wait / 1000} s`);
    await deps.sleep(wait);
    if (landed !== undefined && (await landed())) return undefined;
  }
}

/** A read: its stdout, which a read always has. */
export async function read(deps: Deps, args: string[]): Promise<string> {
  return (await call(deps, args)) as string;
}

const graphqlArgs = (query: string, vars: Record<string, string | number>) => [
  'api',
  'graphql',
  '-f',
  `query=${query}`,
  // -F types a number; -f keeps a string a string, even one that starts with @.
  ...Object.entries(vars).flatMap(([key, value]) => [
    typeof value === 'number' ? '-F' : '-f',
    `${key}=${value}`,
  ]),
];

function data<T>(args: string[], stdout: string): T {
  const parsed = JSON.parse(stdout) as { data?: T; errors?: unknown[] };
  if (parsed.errors !== undefined && parsed.errors.length > 0)
    throw new GhError(args, { code: 0, stdout: '', stderr: JSON.stringify(parsed.errors) });
  if (parsed.data === undefined) throw new GhError(args, { code: 0, stdout, stderr: 'no data' });
  return parsed.data;
}

export async function query<T>(
  deps: Deps,
  text: string,
  vars: Record<string, string | number>,
): Promise<T> {
  const args = graphqlArgs(text, vars);
  return data<T>(args, await read(deps, args));
}

/** A GraphQL write; see `call` for `landed`. */
export async function mutate(
  deps: Deps,
  text: string,
  vars: Record<string, string | number>,
  landed?: () => Promise<boolean>,
): Promise<void> {
  const args = graphqlArgs(text, vars);
  const stdout = await call(deps, args, landed);
  if (stdout !== undefined) data(args, stdout);
}

export interface Repo {
  owner: string;
  name: string;
  /** owner/name */
  slug: string;
}

/** `--repo owner/name`, else the repository of this checkout's remote. */
export async function detectRepo(deps: Deps, given?: string): Promise<Repo> {
  const slug =
    given ??
    (
      await read(deps, ['repo', 'view', '--json', 'nameWithOwner', '--jq', '.nameWithOwner'])
    ).trim();
  const [, owner, name] = /^([\w.-]+)\/([\w.-]+)$/.exec(slug) ?? [];
  if (owner === undefined || name === undefined)
    throw new PrError(`'${slug}' is not a repository: --repo takes owner/name`);
  return { owner, name, slug };
}

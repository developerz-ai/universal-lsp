/** Subprocess helpers. Every shell-out in scripts/ goes through here. */
import { setTimeout as delay } from 'node:timers/promises';

import { fail, step } from './log.ts';

export interface RunResult {
  code: number;
  stdout: string;
  stderr: string;
}

/** `text` as one word of a command somebody may paste into a shell. */
export const shellWord = (text: string) =>
  /^[\w./@%+:,=-]+$/.test(text) ? text : `'${text.replaceAll("'", `'\\''`)}'`;

type Child = Pick<Bun.Subprocess, 'pid' | 'exitCode' | 'signalCode' | 'kill'>;

const SIGNALS = { SIGHUP: 1, SIGINT: 2, SIGTERM: 15 } as const;
const GRACE_MS = 5_000;
const IN_GROUP = 'ULSP_SCRIPT_GROUP';
/**
 * Each command leads a process group, so that a signal reaches all it started and
 * nothing else. A script that another one started stays in that one's group.
 */
export const OWN_GROUP = process.platform !== 'win32' && !process.env[IN_GROUP];
process.env[IN_GROUP] = '1';

/** The commands that are not finished. */
const live = new Set<Child>();

/** Signal the group of `child`, else `child`; whether there was anything left. 0 only asks. */
export function send(child: Child, name: NodeJS.Signals | 0): boolean {
  try {
    process.kill(-child.pid, name);
    return true;
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ESRCH') throw error;
  }
  const runs = child.exitCode === null && child.signalCode === null;
  if (runs && name !== 0) child.kill(name);
  return runs;
}

/**
 * A signal ends what this script started before it ends the script. `cmake
 * --build` dies of a SIGTERM without telling ninja, so the whole group gets it: a
 * cancelled `timeout 600 bin/dev build` used to go on compiling, unseen.
 */
async function stop(code: number) {
  stopping = true;
  let left = [...live].filter((child) => send(child, 'SIGTERM'));
  const deadline = Date.now() + GRACE_MS;
  while (left.length > 0 && Date.now() < deadline) {
    await delay(50);
    left = left.filter((child) => send(child, 0));
  }
  for (const child of left) send(child, 'SIGKILL');
  process.exit(128 + code);
}

let listening = false;
let stopping = false;

/** From here on a signal ends this script through stop(); a second one ends it at once. */
export function stopOnSignals() {
  if (listening) return;
  listening = true;
  for (const name of Object.keys(SIGNALS) as Array<keyof typeof SIGNALS>)
    process.once(name, () => stop(SIGNALS[name]));
}

/**
 * Hold a child to the same rule until `work` is done: its exit, unless the caller also
 * waits for its output, which a worker it left behind may keep open. Spawn it with
 * `detached: OWN_GROUP`. Never returns once a signal is ending the script: the caller
 * must not act on the result.
 */
export async function track<T>(child: Child, work: Promise<T>): Promise<T> {
  stopOnSignals();
  live.add(child);
  try {
    const result = await work;
    return stopping ? await new Promise<never>(() => {}) : result;
  } finally {
    live.delete(child);
  }
}

/**
 * Run a command, capture output, never throw. `env` replaces the inherited
 * environment; `stdin` is written to the command's standard input; `fds` stay
 * open in the command (a tree lock: scripts/lib/tree-lock.ts).
 */
export async function run(
  argv: string[],
  cwd?: string,
  env?: Record<string, string | undefined>,
  stdin?: string,
  fds: number[] = [],
): Promise<RunResult> {
  const proc = Bun.spawn(argv, {
    cwd,
    env: env ?? process.env,
    detached: OWN_GROUP,
    stdio: [stdin === undefined ? 'ignore' : new Blob([stdin]), 'pipe', 'pipe', ...fds],
  });
  const output = [new Response(proc.stdout).text(), new Response(proc.stderr).text()] as const;
  const [code, stdout, stderr] = await track(proc, Promise.all([proc.exited, ...output]));
  return { code, stdout, stderr };
}

/** Run a command on this terminal and return its exit code. */
export async function attach(argv: string[], cwd?: string, fds: number[] = []): Promise<number> {
  const proc = Bun.spawn(argv, {
    cwd,
    env: process.env,
    detached: OWN_GROUP,
    stdio: ['inherit', 'inherit', 'inherit', ...fds],
  });
  return track(proc, proc.exited);
}

/** Run a command with inherited output; exit non-zero on failure. */
export async function runOrThrow(argv: string[], cwd?: string, fds: number[] = []): Promise<void> {
  const proc = Bun.spawn(argv, {
    cwd,
    env: process.env,
    detached: OWN_GROUP,
    stdio: ['ignore', 'inherit', 'inherit', ...fds],
  });
  const code = await track(proc, proc.exited);
  if (code !== 0) {
    fail(`${argv.join(' ')} exited ${code}`);
    process.exit(code);
  }
}

/** Says every `everyMs` that `what` goes on: a long silence looks like a hang. */
export function stillRunning(what: string, everyMs = 60_000): Disposable {
  const began = Date.now();
  const timer = setInterval(
    () => step(`${what}: still running, ${Math.round((Date.now() - began) / 1000)} s`),
    everyMs,
  );
  return { [Symbol.dispose]: () => clearInterval(timer) };
}

/** Run a step whose output matters only when it fails; then print all of it and exit as it did. */
export async function quietly(argv: string[], cwd?: string, fds: number[] = []): Promise<void> {
  const result = await run(argv, cwd, undefined, undefined, fds);
  if (result.code === 0) return;
  console.error(`${result.stdout}${result.stderr}`.trimEnd());
  fail(`${argv.join(' ')} exited ${result.code}`);
  process.exit(result.code);
}

export async function has(bin: string): Promise<boolean> {
  return (await run(['sh', '-c', `command -v ${bin}`])).code === 0;
}

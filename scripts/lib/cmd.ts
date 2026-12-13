/** Subprocess helpers. Every shell-out in scripts/ goes through here. */
import { setTimeout as delay } from 'node:timers/promises';

import { fail } from './log.ts';

export interface RunResult {
  code: number;
  stdout: string;
  stderr: string;
}

/** `text` as one word of a command somebody may paste into a shell. */
export const shellWord = (text: string) =>
  /^[\w./@%+:,=-]+$/.test(text) ? text : `'${text.replaceAll("'", `'\\''`)}'`;

type Child = Pick<Bun.Subprocess, 'pid' | 'exited'>;

/** Everything this process started and has not seen end. */
const live = new Set<Child>();
const SIGNALS = { SIGHUP: 1, SIGINT: 2, SIGTERM: 15 } as const;
const GRACE_MS = 5_000;

/** `roots` and all they started, read before anything dies: an orphan names no ancestor. */
function descendants(roots: number[]): number[] {
  if (Bun.which('ps') === null) return roots; // A slim container: the direct children only.
  const table = Bun.spawnSync(['ps', '-A', '-o', 'pid=,ppid=']).stdout.toString();
  const children = new Map<number, number[]>();
  for (const line of table.split('\n')) {
    const [pid = 0, parent = 0] = line.trim().split(/\s+/).map(Number);
    children.set(parent, [...(children.get(parent) ?? []), pid]);
  }
  const all = [...roots];
  for (let i = 0; i < all.length; i++) all.push(...(children.get(all[i] as number) ?? []));
  return all;
}

function alive(pid: number): boolean {
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return (error as NodeJS.ErrnoException).code !== 'ESRCH';
  }
}

function signal(pids: number[], name: NodeJS.Signals) {
  for (const pid of pids) {
    try {
      process.kill(pid, name);
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code !== 'ESRCH') throw error; // ESRCH: already gone.
    }
  }
}

/**
 * A signal ends what this script started before it ends the script. `cmake
 * --build` dies of a SIGTERM without telling ninja, so the whole tree gets it: a
 * cancelled `timeout 600 bin/dev build` used to go on compiling, unseen.
 */
async function stop(code: number) {
  stopping = true;
  const pids = descendants([...live].map((child) => child.pid));
  signal(pids, 'SIGTERM');
  // Not only the children: a launcher that dies at once may leave a worker that ignores this.
  const deadline = Date.now() + GRACE_MS;
  let left = pids.filter(alive);
  while (left.length > 0 && Date.now() < deadline) {
    await delay(50);
    left = left.filter(alive);
  }
  signal(descendants(left), 'SIGKILL');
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

/** Hold a child this module did not start to the same rule. */
export function track<T extends Child>(child: T): T {
  stopOnSignals();
  live.add(child);
  child.exited.finally(() => live.delete(child));
  return child;
}

/** Its exit code; never, once a signal is ending the script: the caller must not act on it. */
async function ended(child: Child): Promise<number> {
  const code = await track(child).exited;
  return stopping ? new Promise(() => {}) : code;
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
    stdio: [stdin === undefined ? 'ignore' : new Blob([stdin]), 'pipe', 'pipe', ...fds],
  });
  const [code, stdout, stderr] = await Promise.all([
    ended(proc),
    new Response(proc.stdout).text(),
    new Response(proc.stderr).text(),
  ]);
  return { code, stdout, stderr };
}

/** Run a command on this terminal and return its exit code. */
export async function attach(argv: string[], cwd?: string, fds: number[] = []): Promise<number> {
  const proc = Bun.spawn(argv, {
    cwd,
    env: process.env,
    stdio: ['inherit', 'inherit', 'inherit', ...fds],
  });
  return ended(proc);
}

/** Run a command with inherited output; exit non-zero on failure. */
export async function runOrThrow(argv: string[], cwd?: string, fds: number[] = []): Promise<void> {
  const proc = Bun.spawn(argv, {
    cwd,
    env: process.env,
    stdio: ['ignore', 'inherit', 'inherit', ...fds],
  });
  const code = await ended(proc);
  if (code !== 0) {
    fail(`${argv.join(' ')} exited ${code}`);
    process.exit(code);
  }
}

export async function has(bin: string): Promise<boolean> {
  return (await run(['sh', '-c', `command -v ${bin}`])).code === 0;
}

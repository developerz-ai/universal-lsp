/**
 * Timed subprocess runs with peak RSS. Wall time is measured here; peak RSS comes
 * from GNU time (`/usr/bin/time -f`), written to a side file so it never mixes
 * with the measured program's stderr.
 */
import { existsSync, readFileSync, rmSync } from 'node:fs';
import { join } from 'node:path';

export interface Timed {
  argv: string[];
  code: number;
  /** Set when the process died of a signal: a crash, whatever the exit code says. */
  signal: string | null;
  stdout: string;
  stderr: string;
  ms: number;
  /** Peak resident set, KiB; null when GNU time is not installed. */
  rssKib: number | null;
  timedOut: boolean;
}

const GNU_TIME = '/usr/bin/time';

/** Parses the side file written by `/usr/bin/time -f '%M %x'` (plus its signal note). */
export function parseTimeFile(text: string): { rssKib: number | null; signal: string | null } {
  const sig = /Command terminated by signal (\d+)/.exec(text);
  const last = text.trim().split('\n').at(-1) ?? '';
  const m = /^(\d+) (-?\d+)$/.exec(last.trim());
  return { rssKib: m ? Number(m[1]) : null, signal: sig ? `SIG${sig[1]}` : null };
}

export interface RunOpts {
  cwd?: string;
  env?: Record<string, string>;
  stdin?: string;
  timeoutMs?: number;
  /** Scratch dir for GNU time's side file. */
  scratch: string;
}

let seq = 0;

export async function timed(argv: string[], opts: RunOpts): Promise<Timed> {
  const side = join(opts.scratch, `time-${process.pid}-${seq++}.txt`);
  const useTime = existsSync(GNU_TIME);
  const full = useTime ? [GNU_TIME, '-o', side, '-f', '%M %x', ...argv] : argv;
  const started = performance.now();
  const proc = Bun.spawn(full, {
    cwd: opts.cwd,
    env: { ...process.env, ...opts.env },
    stdin: opts.stdin === undefined ? 'ignore' : new TextEncoder().encode(opts.stdin),
    stdout: 'pipe',
    stderr: 'pipe',
  });
  let timedOut = false;
  const timer = opts.timeoutMs
    ? setTimeout(() => {
        timedOut = true;
        proc.kill('SIGKILL');
      }, opts.timeoutMs)
    : undefined;
  const [stdout, stderr] = await Promise.all([
    new Response(proc.stdout).text(),
    new Response(proc.stderr).text(),
  ]);
  const code = await proc.exited;
  const ms = performance.now() - started;
  if (timer) clearTimeout(timer);
  let rssKib: number | null = null;
  let signal: string | null = proc.signalCode ?? null;
  if (useTime && existsSync(side)) {
    const parsed = parseTimeFile(readFileSync(side, 'utf8'));
    rssKib = parsed.rssKib;
    signal = signal ?? parsed.signal;
    rmSync(side, { force: true });
  }
  return { argv, code, signal, stdout, stderr, ms, rssKib, timedOut };
}

/** VmRSS of a live process in KiB (Linux /proc); null when unreadable. */
export function rssOf(pid: number): number | null {
  try {
    const m = /^VmRSS:\s+(\d+) kB/m.exec(readFileSync(`/proc/${pid}/status`, 'utf8'));
    return m ? Number(m[1]) : null;
  } catch {
    return null;
  }
}

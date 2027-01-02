/**
 * Timed subprocess runs with peak RSS. Wall time is measured here; peak RSS and CPU
 * time come from GNU time (`/usr/bin/time -f`), written to a side file so it never mixes
 * with the measured program's stderr.
 */
import { existsSync, readFileSync, rmSync } from 'node:fs';
import { join } from 'node:path';
import { send, track } from '../../lib/cmd.ts';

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
  /** User + system CPU time, 10 ms resolution; null when GNU time is not installed. */
  cpuMs: number | null;
  timedOut: boolean;
}

const GNU_TIME = '/usr/bin/time';

/** macOS has a `time` of BSD at that path: it knows no `-f`, and runs nothing. */
export const hasGnuTime = (platform: string = process.platform): boolean =>
  platform === 'linux' && existsSync(GNU_TIME);

/** Parses the side file written by `/usr/bin/time -f '%M %x %U %S'` (plus its signal note). */
export function parseTimeFile(text: string): {
  rssKib: number | null;
  cpuMs: number | null;
  signal: string | null;
} {
  const sig = /Command terminated by signal (\d+)/.exec(text);
  const last = text.trim().split('\n').at(-1) ?? '';
  const m = /^(\d+) -?\d+ (\d+\.\d+) (\d+\.\d+)$/.exec(last.trim());
  return {
    rssKib: m ? Number(m[1]) : null,
    cpuMs: m ? Math.round((Number(m[2]) + Number(m[3])) * 1000) : null,
    signal: sig ? `SIG${sig[1]}` : null,
  };
}

export interface RunOpts {
  cwd?: string;
  env?: Record<string, string | undefined>;
  stdin?: string;
  timeoutMs?: number;
  /** Scratch dir for GNU time's side file. */
  scratch: string;
}

let seq = 0;

export async function timed(argv: string[], opts: RunOpts): Promise<Timed> {
  const side = join(opts.scratch, `time-${process.pid}-${seq++}.txt`);
  const useTime = hasGnuTime();
  const full = useTime ? [GNU_TIME, '-o', side, '-f', '%M %x %U %S', ...argv] : argv;
  const started = performance.now();
  const proc = Bun.spawn(full, {
    cwd: opts.cwd,
    env: { ...process.env, ...opts.env },
    stdin: opts.stdin === undefined ? 'ignore' : new TextEncoder().encode(opts.stdin),
    stdout: 'pipe',
    stderr: 'pipe',
    // Its own group always: at the deadline GNU time must not die alone.
    detached: process.platform !== 'win32',
  });
  let timedOut = false;
  const timer = opts.timeoutMs
    ? setTimeout(() => {
        timedOut = true;
        send(proc, 'SIGKILL');
      }, opts.timeoutMs)
    : undefined;
  const output = [new Response(proc.stdout).text(), new Response(proc.stderr).text()] as const;
  const [code, stdout, stderr] = await track(proc, Promise.all([proc.exited, ...output]));
  const ms = performance.now() - started;
  if (timer) clearTimeout(timer);
  let rssKib: number | null = null;
  let cpuMs: number | null = null;
  let signal: string | null = proc.signalCode ?? null;
  if (useTime && existsSync(side)) {
    const parsed = parseTimeFile(readFileSync(side, 'utf8'));
    rssKib = parsed.rssKib;
    cpuMs = parsed.cpuMs;
    signal = signal ?? parsed.signal;
    rmSync(side, { force: true });
  }
  return { argv, code, signal, stdout, stderr, ms, rssKib, cpuMs, timedOut };
}

export interface Memory {
  /** VmRSS: everything resident. */
  rssKib: number;
  /** RssAnon: the heap and stacks — what the process itself holds. The rest of
   * VmRSS is file-backed (the binary, the mapped cache): clean pages, bounded by
   * the files' sizes, that the kernel reclaims under pressure. */
  anonKib: number;
}

/** Pure: VmRSS and RssAnon of one /proc/<pid>/status text; null when either is missing. */
export function parseProcStatus(text: string): Memory | null {
  const rss = /^VmRSS:\s+(\d+) kB/m.exec(text);
  const anon = /^RssAnon:\s+(\d+) kB/m.exec(text);
  return rss && anon ? { rssKib: Number(rss[1]), anonKib: Number(anon[1]) } : null;
}

/** Resident memory of a live process (Linux /proc); null when unreadable. */
export function memoryOf(pid: number): Memory | null {
  try {
    return parseProcStatus(readFileSync(`/proc/${pid}/status`, 'utf8'));
  } catch {
    return null;
  }
}

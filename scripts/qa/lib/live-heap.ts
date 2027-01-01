/**
 * The bytes a running `ulsp` holds in its heap, read from the allocator's own pages by a
 * debugger. RSS says what the kernel gave; this says how much of it something still uses,
 * so a leak and a heap full of holes are told apart whatever the allocator does with freed
 * pages. Needs Linux, gdb, passwordless sudo and a build with the allocator's types in it.
 */
import { join } from 'node:path';

import { run } from '../../lib/cmd.ts';

export interface LiveHeap {
  /** Blocks in use, MiB. */
  usedMib: number;
  /** The pages that hold them, MiB. */
  areaMib: number;
  /** Freed by another thread than the one that has the page, which did not take them back yet, MiB. */
  waitingMib: number;
  /** The pages whose thread has ended, and that no other has taken over, MiB. */
  leftMib: number;
}

/** Why there is no number. `broken`: everything that it needs is there, and it failed. */
export interface NoReading {
  why: string;
  broken: boolean;
}

/** Pure: the line live-heap.gdb.py prints; null when it is not there. */
export function parseLiveHeap(out: string): LiveHeap | null {
  const m = /^live-heap used=(\d+) area=(\d+) waiting=(\d+) left=(\d+) segments=[1-9]\d*$/m.exec(
    out,
  );
  if (!m) return null;
  const [usedMib = 0, areaMib = 0, waitingMib = 0, leftMib = 0] = m
    .slice(1)
    .map((bytes) => Number(bytes) / 2 ** 20);
  return { usedMib, areaMib, waitingMib, leftMib };
}

/** Pure: what a gdb that printed no number says of it. */
export function lastWords(out: string): string {
  const lines = out.split('\n').map((line) => line.trim());
  return (
    lines.findLast((line) => /error|exception|no symbol|no type|not permitted/i.test(line)) ??
    lines.findLast((line) => line !== '') ??
    'gdb said nothing'
  );
}

/** Stops the process for some seconds: never while something is timed. */
export async function liveHeapOf(pid: number): Promise<LiveHeap | NoReading> {
  if (process.platform !== 'linux') return { why: 'needs Linux', broken: false };
  const missing = ['gdb', 'sudo'].filter((tool) => !Bun.which(tool));
  if (missing.length) return { why: `needs ${missing.join(' and ')}`, broken: false };
  if ((await run(['sudo', '-n', 'true'])).code !== 0) {
    return { why: 'needs sudo without a password', broken: false };
  }
  const script = join(import.meta.dir, 'live-heap.gdb.py');
  const res = await run(['sudo', '-n', 'gdb', '-p', String(pid), '-batch', '-x', script]);
  return (
    parseLiveHeap(res.stdout) ?? { why: lastWords(`${res.stdout}\n${res.stderr}`), broken: true }
  );
}

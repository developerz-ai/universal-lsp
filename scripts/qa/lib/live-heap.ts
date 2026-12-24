/**
 * The bytes a running `ulsp` holds in its heap, read from the allocator's own pages by a
 * debugger. RSS says what the kernel gave; this says how much of it something still uses,
 * so a leak and a heap full of holes are told apart whatever the allocator does with freed
 * pages. Needs Linux, gdb, passwordless sudo and a binary with symbols: null without.
 */
import { join } from 'node:path';

import { run } from '../../lib/cmd.ts';

export interface LiveHeap {
  /** Blocks in use, MiB; one another thread freed counts until its owner collects. */
  usedMib: number;
  /** The pages that hold them, MiB. */
  areaMib: number;
}

/** Pure: the line live-heap.gdb.py prints; null when it is not there. */
export function parseLiveHeap(out: string): LiveHeap | null {
  const m = /^live-heap used=(\d+) area=(\d+) heaps=[1-9]\d*$/m.exec(out);
  return m ? { usedMib: Number(m[1]) / 2 ** 20, areaMib: Number(m[2]) / 2 ** 20 } : null;
}

/** Stops the process for some seconds: never while something is timed. */
export async function liveHeapOf(pid: number): Promise<LiveHeap | null> {
  if (process.platform !== 'linux' || !Bun.which('gdb') || !Bun.which('sudo')) return null;
  const script = join(import.meta.dir, 'live-heap.gdb.py');
  const res = await run(['sudo', '-n', 'gdb', '-p', String(pid), '-batch', '-x', script]);
  return parseLiveHeap(res.stdout);
}

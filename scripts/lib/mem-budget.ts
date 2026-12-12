#!/usr/bin/env bun
/**
 * Worker counts for the gate and the dev builder, sized from the memory the
 * kernel actually lets us use. A container's CPU count says nothing about its
 * RAM: 16 cores behind a 10 GiB cgroup made the dev build reserve >10 GiB and
 * get OOM-killed. Reserve for single-process phases first, then split what is
 * left between ctest and compiler workers.
 *
 *   bun run scripts/lib/mem-budget.ts --shell        # export KEY=VALUE pairs
 *   bun run scripts/lib/mem-budget.ts --ctest-workers
 *   bun run scripts/lib/mem-budget.ts --cmake-workers
 */
import { readFileSync } from 'node:fs';
import { totalmem } from 'node:os';
import { posix } from 'node:path';

const GIB = 1024;
export const MIB = 1024 * 1024;
/** Upper bound on the fallback: a big uncapped host still gets a fixed plan. */
export const FALLBACK_MIB = 8 * GIB;
/** clang-format alone was measured at ~3.44 GiB; leave room for the toolchain. */
export const SINGLE_PROCESS_RESERVE_MIB = 4 * GIB;
export const MIB_PER_CTEST_WORKER = 1 * GIB;
export const MIB_PER_BUILD_WORKER = 1536;

const V2_MEMORY_MAX = '/sys/fs/cgroup/memory.max';
const V1_MEMORY_LIMIT = '/sys/fs/cgroup/memory/memory.limit_in_bytes';
/** Linux reports v1's "no limit" as the signed 64-bit max rounded to a page. */
const V1_UNLIMITED = 9223372036854771712n;

export type CgroupReader = (path: string) => string | undefined;
export interface PhysicalMemoryReader {
  totalmem(): number;
}

export interface WorkerPlan {
  /** Effective memory budget, MiB. */
  memoryMib: number;
  /** Where that budget came from, for the startup line. */
  source: string;
  ctestWorkers: number;
  cmakeWorkers: number;
}

export interface PlanOptions {
  cgroupLimitBytes?: number;
  cpuCount?: number;
  read?: CgroupReader;
  physical?: PhysicalMemoryReader;
}

/** `navigator.hardwareConcurrency` is the CPU ceiling in Bun and is >= 1. */
export const DEFAULT_CPU_COUNT = Math.max(1, navigator.hardwareConcurrency || 1);

const readCgroup: CgroupReader = (path) => {
  try {
    return readFileSync(path, 'utf8').trim();
  } catch {
    return undefined;
  }
};

function parseLimit(text: string | undefined): number | undefined {
  if (text === undefined) return undefined;
  const value = text.trim();
  if (!/^\d+$/.test(value)) return undefined;
  const bytes = BigInt(value);
  // v1 writes MAX_I64 (or a page-rounded form of it) when there is no limit.
  if (bytes <= 0n || bytes >= V1_UNLIMITED || bytes > BigInt(Number.MAX_SAFE_INTEGER)) {
    return undefined;
  }
  return Number(bytes);
}

/**
 * Effective cgroup memory limit in bytes, or undefined when uncapped.
 * Reading is best effort: a missing or unreadable control file is not a cap.
 */
export function cgroupLimitBytes(
  read: CgroupReader = readCgroup,
  proc = { cgroup: '/proc/self/cgroup', mountinfo: '/proc/self/mountinfo' },
): number | undefined {
  const readLimit = (path: string): number | undefined => {
    try {
      return parseLimit(read(path));
    } catch {
      return undefined;
    }
  };
  const safeRead = (path: string): string => {
    try {
      return read(path) ?? '';
    } catch {
      return '';
    }
  };
  const groups = safeRead(proc.cgroup)
    .split('\n')
    .map((line) => {
      const first = line.indexOf(':');
      const second = first < 0 ? -1 : line.indexOf(':', first + 1);
      return second < 0
        ? []
        : [line.slice(0, first), line.slice(first + 1, second), line.slice(second + 1)];
    });
  const limits: number[] = [];
  let discovered = false;
  for (const line of safeRead(proc.mountinfo).split('\n')) {
    const [before, after] = line.split(' - ');
    if (!before || !after) continue;
    const fields = before.split(' ');
    const fs = after.split(' ');
    const v2 = fs[0] === 'cgroup2';
    if (!v2 && !(fs[0] === 'cgroup' && fs[2]?.split(',').includes('memory'))) continue;
    const group = groups.find((g) => (v2 ? g[1] === '' : g[1]?.split(',').includes('memory')));
    const decode = (s: string) =>
      s.replace(/\\([0-7]{3})/g, (_, oct: string) => String.fromCharCode(Number.parseInt(oct, 8)));
    const root = fields[3] && decode(fields[3]);
    const mount = fields[4] && decode(fields[4]);
    const path = group?.[2];
    if (!root || !mount || !path || (root !== '/' && path !== root && !path.startsWith(`${root}/`)))
      continue;
    discovered = true;
    let current = posix.join(mount, root === '/' ? path : path.slice(root.length));
    const file = v2 ? 'memory.max' : 'memory.limit_in_bytes';
    while (current === mount || current.startsWith(`${mount}/`)) {
      const limit = readLimit(posix.join(current, file));
      if (limit !== undefined) limits.push(limit);
      if (current === mount) break;
      current = posix.dirname(current);
    }
  }
  if (limits.length) return Math.min(...limits);
  if (discovered) return undefined;
  return readLimit(V2_MEMORY_MAX) ?? readLimit(V1_MEMORY_LIMIT);
}

/** Smallest plan that fits the budget, with at least one worker of each kind. */
export function planGateWorkers(options: PlanOptions = {}): WorkerPlan {
  const limit = options.cgroupLimitBytes ?? cgroupLimitBytes(options.read ?? readCgroup);
  const cpus = Math.max(1, options.cpuCount ?? DEFAULT_CPU_COUNT);
  let memoryMib: number;
  let source: string;
  if (limit !== undefined) {
    memoryMib = Math.floor(limit / MIB);
    source = 'cgroup';
  } else {
    const physicalBytes = options.physical ? options.physical.totalmem() : totalmem();
    const physicalMib = Math.floor(physicalBytes / MIB);
    const capped = physicalMib > 0 && physicalMib - GIB < FALLBACK_MIB;
    memoryMib = capped ? Math.max(1, physicalMib - GIB) : FALLBACK_MIB;
    source = capped ? 'physical fallback' : 'uncapped fallback';
  }
  const available = Math.max(0, memoryMib - SINGLE_PROCESS_RESERVE_MIB);
  return {
    memoryMib,
    source,
    ctestWorkers: Math.min(cpus, Math.max(1, Math.floor(available / MIB_PER_CTEST_WORKER))),
    cmakeWorkers: Math.min(cpus, Math.max(1, Math.floor(available / MIB_PER_BUILD_WORKER))),
  };
}

/** The memory-budget line logged by the gate at startup. */
export function budgetLine(plan: WorkerPlan): string {
  return `memory budget ${plan.memoryMib} MiB (${plan.source}), workers ctest=${plan.ctestWorkers} cmake=${plan.cmakeWorkers}`;
}

function main(argv: string[]): number {
  const plan = planGateWorkers();
  const pairs = {
    CTEST_PARALLEL_LEVEL: String(plan.ctestWorkers),
    CMAKE_BUILD_PARALLEL_LEVEL: String(plan.cmakeWorkers),
  };
  if (argv.includes('--shell')) {
    for (const [key, value] of Object.entries(pairs)) console.log(`export ${key}=${value}`);
  } else if (argv.includes('--ctest-workers')) {
    console.log(pairs.CTEST_PARALLEL_LEVEL);
  } else if (argv.includes('--cmake-workers')) {
    console.log(pairs.CMAKE_BUILD_PARALLEL_LEVEL);
  } else {
    console.error('usage: mem-budget.ts --shell | --ctest-workers | --cmake-workers');
    return 2;
  }
  return 0;
}

if (import.meta.main) process.exit(main(process.argv.slice(2)));

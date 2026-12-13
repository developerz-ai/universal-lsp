#!/usr/bin/env bun
/**
 * Gate worker sizing from the effective cgroup memory cap.
 *
 * The gate is not one workload. clang-format runs as a single process (measured
 * ~3.44 GiB here), so it cannot be split by adding workers; the workers that can
 * be split are ctest and ninja's build edges. Size those from the memory budget
 * left after the single-process reserve, with the core count as a ceiling.
 *
 * A box with no readable cap (a laptop, a devcontainer without a limit) gets a
 * bounded fallback, not every core in the machine: the point is a predictable
 * reservation a developer can also afford locally.
 */
import { readFileSync } from 'node:fs';
import { availableParallelism, totalmem } from 'node:os';
import { posix } from 'node:path';

export const MIB = 1024 * 1024;
export const GIB = 1024 * MIB;
export const FALLBACK_MIB = 8 * 1024;
/** One clang-format process alone reached 3.44 GiB in a measured gate run. */
export const SINGLE_PROCESS_RESERVE_MIB = 4 * 1024;
const MIB_PER_CTEST_WORKER = 1024;
const MIB_PER_BUILD_WORKER = 1536;
/** Keep at least this much of physical memory for the shell and the editor. */
const PHYSICAL_HEADROOM_MIB = 1024;

export type CgroupReader = (path: string) => string | null;
type CgroupSource = 'cgroup v2' | 'cgroup v1';
export type LimitSource =
  | CgroupSource
  | 'uncapped fallback'
  | 'uncapped fallback (physical memory)';

interface CgroupLimit {
  bytes: number;
  source: CgroupSource;
}

export interface GateBudget {
  memoryMiB: number;
  source: LimitSource;
  ctestWorkers: number;
  cmakeBuildWorkers: number;
}

export interface BudgetInputs {
  reader?: CgroupReader;
  cpus?: number;
  totalMemoryBytes?: number;
}

const V2 = '/sys/fs/cgroup/memory.max';
const V1 = '/sys/fs/cgroup/memory/memory.limit_in_bytes';

const readFile: CgroupReader = (path) => {
  try {
    return readFileSync(path, 'utf8');
  } catch {
    return null;
  }
};

/** Parse one cgroup limit file. `null` means no usable cap was found there. */
function parseLimit(text: string | null, source: CgroupSource): CgroupLimit | null {
  const value = text?.trim();
  if (!value || !/^\d+$/.test(value)) return null;
  const bytes = Number(value);
  // This also rejects cgroup v1's page-rounded 64-bit unlimited sentinel.
  if (!Number.isSafeInteger(bytes) || bytes <= 0) return null;
  return { bytes, source };
}

/** Resolve the process membership against each visible cgroup mount. */
export function cgroupLimitBytes(
  reader: CgroupReader = readFile,
  proc = { cgroup: '/proc/self/cgroup', mountinfo: '/proc/self/mountinfo' },
): CgroupLimit | null {
  const read: CgroupReader = (path) => {
    try {
      return reader(path);
    } catch {
      return null;
    }
  };
  const memberships = (read(proc.cgroup) ?? '').split('\n').map((entry) => entry.split(':'));
  const mounts = read(proc.mountinfo) ?? '';
  let effective: CgroupLimit | null = null;
  let unresolvableRoot: string | null = null;
  let resolved = false;
  const decodeMountPath = (value: string) =>
    value.replace(/\\([0-7]{3})/g, (_, octal) => String.fromCharCode(parseInt(octal, 8)));
  for (const line of mounts.split('\n')) {
    const [before, after] = line.split(' - ');
    if (!after) continue;
    const fields = before.split(' ');
    const [type, , options] = after.split(' ');
    const v2 = type === 'cgroup2';
    if (!v2 && (type !== 'cgroup' || !options?.split(',').includes('memory'))) continue;
    const membership = memberships.find((parts) =>
      v2 ? parts[0] === '0' && parts[1] === '' : parts[1]?.split(',').includes('memory'),
    );
    if (!membership || !fields[3] || !fields[4]) continue;
    const mountRoot = decodeMountPath(fields[3]);
    if (mountRoot.split('/').includes('..')) {
      unresolvableRoot = mountRoot;
      continue;
    }
    const root = posix.normalize(mountRoot);
    const group = posix.normalize(membership.slice(2).join(':'));
    if (group !== root && !group.startsWith(root === '/' ? '/' : `${root}/`)) continue;
    resolved = true;
    const mount = posix.normalize(decodeMountPath(fields[4]));
    let current = posix.join(mount, posix.relative(root, group));
    const source = v2 ? 'cgroup v2' : 'cgroup v1';
    while (true) {
      const limit = parseLimit(
        read(posix.join(current, v2 ? 'memory.max' : 'memory.limit_in_bytes')),
        source,
      );
      if (limit && (!effective || limit.bytes < effective.bytes)) effective = limit;
      if (current === mount) break;
      current = posix.dirname(current);
    }
  }
  if (!resolved && unresolvableRoot !== null) {
    throw new Error(
      `cannot determine cgroup memory cap: mount root ${unresolvableRoot} is outside the cgroup namespace`,
    );
  }
  if (!resolved) return parseLimit(read(V2), 'cgroup v2') ?? parseLimit(read(V1), 'cgroup v1');
  return effective;
}

const clamp = (value: number, low: number, high: number) => Math.min(Math.max(value, low), high);

/**
 * Plan the gate's split workers. An explicit caller environment variable still
 * wins in the runners; this is only the default they start from.
 */
export function planGateWorkers(
  inputs: BudgetInputs = {},
  limit: CgroupLimit | null = cgroupLimitBytes(inputs.reader ?? readFile),
): GateBudget {
  const cpuCount = Math.max(1, inputs.cpus ?? availableParallelism());
  const physical = inputs.totalMemoryBytes ?? totalmem();
  let memoryMiB: number;
  let source: LimitSource;

  if (limit) {
    memoryMiB = Math.floor(limit.bytes / MIB);
    source = limit.source;
  } else {
    const physicalMiB = Math.floor(physical / MIB) - PHYSICAL_HEADROOM_MIB;
    memoryMiB = Math.min(FALLBACK_MIB, Math.max(1, physicalMiB));
    source =
      physicalMiB < FALLBACK_MIB ? 'uncapped fallback (physical memory)' : 'uncapped fallback';
  }

  const splittable = Math.max(0, memoryMiB - SINGLE_PROCESS_RESERVE_MIB);
  return {
    memoryMiB,
    source,
    ctestWorkers: clamp(Math.floor(splittable / MIB_PER_CTEST_WORKER), 1, cpuCount),
    cmakeBuildWorkers: clamp(Math.floor(splittable / MIB_PER_BUILD_WORKER), 1, cpuCount),
  };
}

export const budgetLine = (
  plan: GateBudget,
  ctest: string | number = plan.ctestWorkers,
  cmake: string | number = plan.cmakeBuildWorkers,
): string =>
  `memory budget ${plan.memoryMiB} MiB (${plan.source}), workers ctest=${ctest} cmake=${cmake}`;

if (import.meta.main) {
  const plan = planGateWorkers();
  const flag = process.argv[2];
  switch (flag) {
    case '--ctest-workers':
      console.log(String(plan.ctestWorkers));
      break;
    case '--cmake-workers':
      console.log(String(plan.cmakeBuildWorkers));
      break;
    case '--shell':
      console.log(`CTEST_PARALLEL_LEVEL=${plan.ctestWorkers}`);
      console.log(`CMAKE_BUILD_PARALLEL_LEVEL=${plan.cmakeBuildWorkers}`);
      break;
    case undefined:
      console.log(budgetLine(plan));
      break;
    default:
      console.error('usage: mem-budget.ts [--shell | --ctest-workers | --cmake-workers]');
      process.exitCode = 2;
  }
}

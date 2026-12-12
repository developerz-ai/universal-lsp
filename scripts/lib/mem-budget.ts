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

export const GIB = 1024 * 1024 * 1024;
/** Absurd values (cgroup v1's near-2^63 "unlimited") are not a usable budget. */
const MAX_CGROUP_BYTES = 2 ** 62;
export const FALLBACK_MIB = 8 * 1024;
/** One clang-format process alone reached 3.44 GiB in a measured gate run. */
export const SINGLE_PROCESS_RESERVE_MIB = 4 * 1024;
const MIB_PER_CTEST_WORKER = 1024;
const MIB_PER_BUILD_WORKER = 1536;
/** Keep at least this much of physical memory for the shell and the editor. */
const PHYSICAL_HEADROOM_MIB = 1024;

export type CgroupReader = (path: string) => string | null;
export type LimitSource =
  | 'cgroup v2'
  | 'cgroup v1'
  | 'uncapped fallback'
  | 'uncapped fallback (physical memory)';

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
function parseLimit(
  text: string | null,
  source: LimitSource,
): { bytes: number; source: LimitSource } | null {
  if (text === null) return null;
  const bytes = Number(text.trim());
  if (!Number.isSafeInteger(bytes) || bytes <= 0 || bytes > MAX_CGROUP_BYTES) return null;
  return { bytes, source };
}

/** Resolve the process membership against each visible cgroup mount. */
export function cgroupLimitBytes(
  reader: CgroupReader = readFile,
): { bytes: number; source: LimitSource } | null {
  const memberships = reader('/proc/self/cgroup');
  const mounts = reader('/proc/self/mountinfo');
  if (memberships === null || mounts === null) {
    return parseLimit(reader(V2), 'cgroup v2') ?? parseLimit(reader(V1), 'cgroup v1');
  }
  let effective: { bytes: number; source: LimitSource } | null = null;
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
    const membership = memberships
      .split('\n')
      .map((entry) => entry.split(':'))
      .find((parts) =>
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
        reader(posix.join(current, v2 ? 'memory.max' : 'memory.limit_in_bytes')),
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
  return effective;
}

const clamp = (value: number, low: number, high: number) => Math.min(Math.max(value, low), high);

/**
 * Plan the gate's split workers. An explicit caller environment variable still
 * wins in the runners; this is only the default they start from.
 */
export function planGateWorkers(
  inputs: BudgetInputs = {},
  limit: { bytes: number; source: LimitSource } | null = cgroupLimitBytes(
    inputs.reader ?? readFile,
  ),
): GateBudget {
  const cpuCount = Math.max(1, inputs.cpus ?? availableParallelism());
  const physical = inputs.totalMemoryBytes ?? totalmem();
  let memoryMiB: number;
  let source: LimitSource;

  if (limit) {
    memoryMiB = Math.floor(limit.bytes / (1024 * 1024));
    source = limit.source;
  } else {
    const physicalMiB = Math.floor(physical / (1024 * 1024)) - PHYSICAL_HEADROOM_MIB;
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

export const budgetLine = (plan: GateBudget): string =>
  `memory budget ${plan.memoryMiB} MiB (${plan.source}), workers ctest=${plan.ctestWorkers} cmake=${plan.cmakeBuildWorkers}`;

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
    default:
      console.log(budgetLine(plan));
      break;
  }
}

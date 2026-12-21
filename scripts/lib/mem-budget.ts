/**
 * How many workers the gate, `bin/dev` and the link pool may run, sized from the
 * memory this process may actually use: the tightest cgroup cap on it, else the
 * machine's RAM less some headroom. A container's core count says nothing about
 * its RAM — 16 cores behind a 10 GiB cap got the dev build killed.
 *
 * The gate runs its steps one after another, so each pool gets the whole budget;
 * ninja and ctest never overlap. ULSP_MEMORY_BUDGET_MIB overrides the detection,
 * and the same variable hands the result to cmake/BuildSpeed.cmake's link pool.
 */
import { readFileSync } from 'node:fs';
import { availableParallelism, totalmem } from 'node:os';
import { posix } from 'node:path';

const MIB = 1024 * 1024;
/** A heavy debug+sanitizer translation unit, with ccache's copy beside it. */
export const MIB_PER_BUILD_WORKER = 1536;
export const MIB_PER_CTEST_WORKER = 1024;
/** One clang-format, clang-tidy or callgrind process: a heavyweight memory user. */
export const MIB_PER_AUX_WORKER = 1536;
/** Left to the shell, the editor and the gate's own processes on an uncapped box. */
export const HEADROOM_MIB = 1024;
export const BUDGET_ENV = 'ULSP_MEMORY_BUDGET_MIB';

/** A file's text, or null when it does not exist or cannot be read. */
export type Reader = (path: string) => string | null;

export class MemBudgetError extends Error {
  constructor(message: string) {
    super(`${message}. Fix: set ${BUDGET_ENV}=<MiB this run may use>.`);
    this.name = 'MemBudgetError';
  }
}

const readFile: Reader = (path) => {
  try {
    return readFileSync(path, 'utf8');
  } catch {
    return null; // Absent on this kernel or in this sandbox: the caller tries the next one.
  }
};

/** One limit file in bytes. `max`, v1's near-2^63 "unlimited" and absence are no limit. */
function limitAt(read: Reader, path: string): number {
  const text = read(path)?.trim() ?? '';
  const bytes = /^\d+$/.test(text) ? Number(text) : 0;
  return bytes > 0 && bytes <= Number.MAX_SAFE_INTEGER ? bytes : Number.POSITIVE_INFINITY;
}

/** The cap where v2 and v1 usually keep it, for a process whose own group cannot be found. */
const usual = (read: Reader) =>
  Math.min(
    limitAt(read, '/sys/fs/cgroup/memory.max'),
    limitAt(read, '/sys/fs/cgroup/memory/memory.limit_in_bytes'),
  );

const unescapeMount = (path: string) =>
  path.replace(/\\([0-7]{3})/g, (_, octal) => String.fromCharCode(Number.parseInt(octal, 8)));

/**
 * The tightest memory cap over this process's cgroup and its ancestors, in bytes;
 * Infinity when every one of them is unlimited, or there is no cgroup filesystem.
 */
export function cgroupLimitBytes(read: Reader = readFile): number {
  const groups = (read('/proc/self/cgroup') ?? '')
    .split('\n')
    // A cgroup name may hold a colon: only the first two separate fields.
    .flatMap((line) => {
      const [, id, controllers = '', path = ''] = /^(\d+):([^:]*):(\/.*)$/.exec(line) ?? [];
      return id === undefined ? [] : [{ id, controllers: controllers.split(','), path }];
    });
  // On a hybrid host v1 owns the memory controller and the v2 mount has no limit
  // files: reading that one would pass for "uncapped".
  const v1 = groups.find((g) => g.controllers.includes('memory'));
  const group = (v1 ?? groups.find((g) => g.id === '0'))?.path;
  if (group === undefined) return usual(read);
  const file = v1 ? 'memory.limit_in_bytes' : 'memory.max';

  let tightest = Number.POSITIVE_INFINITY;
  let located = false;
  let outside = '';
  for (const line of (read('/proc/self/mountinfo') ?? '').split('\n')) {
    const [before = '', after = ''] = line.split(' - ');
    const [type, , options = ''] = after.split(' ');
    if (type !== (v1 ? 'cgroup' : 'cgroup2')) continue;
    if (v1 && !options.split(',').includes('memory')) continue;
    const fields = before.split(' ');
    const root = unescapeMount(fields[3] ?? '');
    const mount = unescapeMount(fields[4] ?? '');
    if (root.split('/').includes('..')) {
      // Mounted from above our cgroup namespace: the mount point is an ancestor,
      // so its cap binds us, but which child below it is ours cannot be told.
      // A sibling's cap (`/../x`) says nothing about ours.
      if (/^(?:\/\.\.)+$/.test(root))
        tightest = Math.min(tightest, limitAt(read, posix.join(mount, file)));
      outside = mount;
      continue;
    }
    const below = posix.relative(root, group);
    if (below.split('/').includes('..')) continue;
    located = true;
    let current = posix.join(mount, below);
    for (;;) {
      tightest = Math.min(tightest, limitAt(read, posix.join(current, file)));
      if (current === mount) break;
      current = posix.dirname(current);
    }
  }
  if (outside && !located) {
    throw new MemBudgetError(
      `cannot read this process's memory cap: ${outside} is mounted from outside its cgroup namespace`,
    );
  }
  return located ? tightest : Math.min(tightest, usual(read));
}

export interface Box {
  read: Reader;
  cpus: number;
  ramBytes: number;
  env: Record<string, string | undefined>;
}

export interface Plan {
  memoryMiB: number;
  source: string;
  build: number;
  ctest: number;
  /** The gate's other process pools: clang-format, clang-tidy and callgrind. */
  aux: number;
}

export function planWorkers(box: Partial<Box> = {}): Plan {
  const { read, cpus, ramBytes, env } = {
    read: readFile,
    cpus: availableParallelism(),
    ramBytes: totalmem(),
    env: process.env,
    ...box,
  };
  const given = env[BUDGET_ENV];
  let memoryMiB: number;
  let source: string;
  if (given) {
    if (!/^[1-9]\d*$/.test(given))
      throw new MemBudgetError(`${BUDGET_ENV}='${given}' is not a whole number of MiB`);
    memoryMiB = Number(given);
    source = BUDGET_ENV;
  } else {
    const cap = cgroupLimitBytes(read);
    const capped = cap < ramBytes;
    memoryMiB = Math.max(
      1,
      Math.floor((capped ? cap : ramBytes) / MIB) - (capped ? 0 : HEADROOM_MIB),
    );
    source = capped ? 'cgroup cap' : `physical memory - ${HEADROOM_MIB} MiB`;
  }
  const workers = (each: number) => Math.max(1, Math.min(cpus, Math.floor(memoryMiB / each)));
  return {
    memoryMiB,
    source,
    build: workers(MIB_PER_BUILD_WORKER),
    ctest: workers(MIB_PER_CTEST_WORKER),
    aux: workers(MIB_PER_AUX_WORKER),
  };
}

/** The variables the plan sets, less those the caller already chose: an override always wins. */
export function planEnv(
  plan: Plan,
  env: Record<string, string | undefined> = process.env,
): Record<string, string> {
  const planned = {
    [BUDGET_ENV]: plan.memoryMiB,
    CMAKE_BUILD_PARALLEL_LEVEL: plan.build,
    CTEST_PARALLEL_LEVEL: plan.ctest,
  };
  return Object.fromEntries(
    Object.entries(planned)
      .filter(([key]) => !env[key])
      .map(([key, value]) => [key, String(value)]),
  );
}

/** What will run, overrides included: `env` is the environment after planEnv. */
export const budgetLine = (plan: Plan, env: Record<string, string | undefined>): string =>
  `memory budget ${plan.memoryMiB} MiB (${plan.source}), workers ` +
  `build=${env.CMAKE_BUILD_PARALLEL_LEVEL} ctest=${env.CTEST_PARALLEL_LEVEL} aux=${plan.aux}`;

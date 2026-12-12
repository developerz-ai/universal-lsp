import { describe, expect, it } from 'bun:test';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import {
  budgetLine,
  type CgroupReader,
  cgroupLimitBytes,
  DEFAULT_CPU_COUNT,
  FALLBACK_MIB,
  MIB,
  type PhysicalMemoryReader,
  planGateWorkers,
} from './mem-budget.ts';

/** A reader over file contents, with the same seam as the real filesystem. */
function reader(files: Record<string, string | undefined>): CgroupReader {
  return (path) => files[path];
}

/** No cgroup files: every uncapped case then has no fallback cap to consult. */
const empty: CgroupReader = () => undefined;

const V2 = '/sys/fs/cgroup/memory.max';
const V1 = '/sys/fs/cgroup/memory/memory.limit_in_bytes';
const MAX_I64 = '9223372036854775807';
const gib = (n: number) => String(n * 1024 * MIB);

describe('cgroup memory limit', () => {
  it('reads the process hierarchy from real files and applies its tightest cap', () => {
    const dir = mkdtempSync(join(tmpdir(), 'mem-budget-'));
    try {
      const mount = join(dir, 'cgroup');
      mkdirSync(join(mount, 'parent', 'child'), { recursive: true });
      writeFileSync(join(dir, 'cgroup.txt'), '0::/parent/child\n');
      writeFileSync(join(dir, 'mountinfo.txt'), `1 0 0:1 / ${mount} rw - cgroup2 cgroup rw\n`);
      writeFileSync(join(mount, 'memory.max'), gib(16));
      writeFileSync(join(mount, 'parent', 'memory.max'), gib(6));
      writeFileSync(join(mount, 'parent', 'child', 'memory.max'), 'max');
      const limit = cgroupLimitBytes(undefined, {
        cgroup: join(dir, 'cgroup.txt'),
        mountinfo: join(dir, 'mountinfo.txt'),
      });
      expect(limit).toBe(6 * 1024 * MIB);
      expect(planGateWorkers({ cgroupLimitBytes: limit, cpuCount: 8 })).toMatchObject({
        ctestWorkers: 2,
        cmakeWorkers: 1,
      });
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
  it('uses the leaf cap when a cgroup path contains colons', () => {
    const dir = mkdtempSync(join(tmpdir(), 'mem-budget-'));
    try {
      const mount = join(dir, 'cgroup');
      mkdirSync(join(mount, 'parent', 'job:build:worker'), { recursive: true });
      writeFileSync(join(dir, 'cgroup.txt'), '0::/parent/job:build:worker\n');
      writeFileSync(join(dir, 'mountinfo.txt'), `1 0 0:1 / ${mount} rw - cgroup2 cgroup rw\n`);
      writeFileSync(join(mount, 'memory.max'), gib(16));
      writeFileSync(join(mount, 'parent', 'job:build:worker', 'memory.max'), gib(6));
      const limit = cgroupLimitBytes(undefined, {
        cgroup: join(dir, 'cgroup.txt'),
        mountinfo: join(dir, 'mountinfo.txt'),
      });
      expect(limit).toBe(6 * 1024 * MIB);
      expect(planGateWorkers({ cgroupLimitBytes: limit, cpuCount: 8 })).toMatchObject({
        ctestWorkers: 2,
        cmakeWorkers: 1,
      });
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
  it('prefers v2 memory.max, falling back to v1 when v2 is absent', () => {
    expect(cgroupLimitBytes(reader({ [V2]: gib(8) }))).toBe(8 * 1024 * MIB);
    expect(cgroupLimitBytes(reader({ [V1]: gib(4) }))).toBe(4 * 1024 * MIB);
    expect(cgroupLimitBytes(reader({ [V2]: gib(8), [V1]: gib(16) }))).toBe(8 * 1024 * MIB);
  });

  it.each([
    ['v2 max', { [V2]: 'max' }],
    ['v2 empty', { [V2]: '' }],
    ['v2 non-numeric', { [V2]: 'lots' }],
    ['v2 negative', { [V2]: '-1' }],
    ['v2 zero', { [V2]: '0' }],
    ['v2 fractional', { [V2]: '1024.5' }],
    ['v1 max', { [V1]: 'max' }],
    ['v1 sentinel', { [V1]: '9223372036854771712' }],
    ['v1 i64 max', { [V1]: MAX_I64 }],
    ['v1 negative', { [V1]: '-1' }],
    ['v1 empty', { [V1]: '' }],
  ])('treats %s as uncapped', (_label, files) => {
    expect(cgroupLimitBytes(reader(files))).toBeUndefined();
  });

  it('stays uncapped when neither cgroup file is present or readable', () => {
    expect(cgroupLimitBytes(empty)).toBeUndefined();
    expect(
      cgroupLimitBytes(() => {
        throw new Error('EIO');
      }),
    ).toBeUndefined();
  });
});

describe('gate worker plan', () => {
  it('reserves 4 GiB, then budgets 1 GiB per ctest and 1.5 GiB per build worker', () => {
    // The fleet box: 16 GiB cap, 16 CPUs. Old default reserved 10367 MiB of a
    // 10240 MiB target; the plan must fit under the cap.
    const plan = planGateWorkers({ cgroupLimitBytes: gib(16), cpuCount: 16 });
    expect(plan).toEqual({
      memoryMib: 16384,
      source: 'cgroup',
      ctestWorkers: 12,
      cmakeWorkers: 8,
    });
    expect(budgetLine(plan)).toBe('memory budget 16384 MiB (cgroup), workers ctest=12 cmake=8');
  });

  it('uses a bounded fallback when the cgroup is uncapped and reports its source', () => {
    const plan = planGateWorkers({
      read: empty,
      physical: { totalmem: () => 16 * 1024 * MIB },
      cpuCount: 16,
    });
    expect(plan).toEqual({
      memoryMib: FALLBACK_MIB,
      source: 'uncapped fallback',
      ctestWorkers: 4,
      cmakeWorkers: 2,
    });
  });

  it('never exceeds the CPU count', () => {
    expect(planGateWorkers({ cgroupLimitBytes: gib(64), cpuCount: 2 })).toMatchObject({
      ctestWorkers: 2,
      cmakeWorkers: 2,
    });
  });

  it('keeps one worker on a tiny cap rather than planning zero', () => {
    expect(planGateWorkers({ cgroupLimitBytes: gib(1), cpuCount: 8 })).toMatchObject({
      ctestWorkers: 1,
      cmakeWorkers: 1,
    });
    expect(planGateWorkers({ cgroupLimitBytes: '1', cpuCount: 8 })).toMatchObject({
      ctestWorkers: 1,
      cmakeWorkers: 1,
    });
  });

  it('reduces the uncapped fallback to physical memory minus 1 GiB on small boxes', () => {
    const physical = { totalmem: () => 6 * 1024 * MIB } as PhysicalMemoryReader;
    expect(planGateWorkers({ read: empty, cpuCount: 16, physical })).toMatchObject({
      memoryMib: 5 * 1024,
      source: 'physical fallback',
      ctestWorkers: 1,
      cmakeWorkers: 1,
    });
    expect(
      planGateWorkers({ read: empty, physical: { totalmem: () => 16 * 1024 * MIB }, cpuCount: 16 }),
    ).toMatchObject({
      memoryMib: FALLBACK_MIB,
    });
  });

  it('defaults to the available CPU count', () => {
    expect(DEFAULT_CPU_COUNT).toBeGreaterThanOrEqual(1);
    expect(planGateWorkers({ cgroupLimitBytes: gib(64) }).ctestWorkers).toBeLessThanOrEqual(
      DEFAULT_CPU_COUNT,
    );
  });
});

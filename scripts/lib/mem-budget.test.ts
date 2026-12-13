import { describe, expect, it } from 'bun:test';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import {
  budgetLine,
  type CgroupReader,
  cgroupLimitBytes,
  FALLBACK_MIB,
  GIB,
  planGateWorkers,
  SINGLE_PROCESS_RESERVE_MIB,
} from './mem-budget.ts';

const V2 = '/sys/fs/cgroup/memory.max';
const V1 = '/sys/fs/cgroup/memory/memory.limit_in_bytes';

/** A reader that answers only the named path, as a cgroup filesystem would. */
const reader =
  (files: Record<string, string>): CgroupReader =>
  (path) =>
    files[path] ?? null;

describe('cgroupLimitBytes', () => {
  it('reads inherited limits from real control files without truncating colons in the path', () => {
    const dir = mkdtempSync(join(tmpdir(), 'mem-budget-'));
    try {
      const mount = join(dir, 'cg');
      const parent = join(mount, 'parent');
      const child = join(parent, 'job:build:worker');
      mkdirSync(child, { recursive: true });
      const proc = { cgroup: join(dir, 'cgroup'), mountinfo: join(dir, 'mountinfo') };
      writeFileSync(proc.cgroup, '0::/parent/job:build:worker\n');
      writeFileSync(proc.mountinfo, `1 0 0:1 / ${mount} rw - cgroup2 cgroup rw\n`);
      writeFileSync(join(mount, 'memory.max'), String(16 * GIB));
      writeFileSync(join(parent, 'memory.max'), String(6 * GIB));
      writeFileSync(join(child, 'memory.max'), 'max');
      expect(planGateWorkers({ cpus: 8 }, cgroupLimitBytes(undefined, proc))).toMatchObject({
        memoryMiB: 6 * 1024,
        source: 'cgroup v2',
        ctestWorkers: 2,
        cmakeBuildWorkers: 1,
      });
      writeFileSync(join(child, 'memory.max'), String(5 * GIB));
      expect(cgroupLimitBytes(undefined, proc)?.bytes).toBe(5 * GIB);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('treats missing or unreadable cgroup files as uncapped', () => {
    expect(cgroupLimitBytes(reader({}))).toBeNull();
    expect(
      cgroupLimitBytes(() => {
        throw new Error('EIO');
      }),
    ).toBeNull();
  });

  it('uses a resolvable mount even when another mount is outside the namespace', () => {
    for (const mounts of [
      [
        '29 23 0:26 /.. /outside rw - cgroup2 cgroup rw',
        '30 23 0:26 / /local rw - cgroup2 cgroup rw',
      ],
      [
        '30 23 0:26 / /local rw - cgroup2 cgroup rw',
        '29 23 0:26 /.. /outside rw - cgroup2 cgroup rw',
      ],
    ]) {
      const plan = planGateWorkers({
        reader: reader({
          '/proc/self/cgroup': '0::/\n',
          '/proc/self/mountinfo': mounts.join('\n'),
          '/local/memory.max': String(2 * GIB),
        }),
        cpus: 4,
        totalMemoryBytes: 16 * GIB,
      });
      expect(plan.memoryMiB).toBe(2048);
      expect(plan.source).toBe('cgroup v2');
    }
  });

  it('rejects a cgroup namespace mount rooted above the namespace', () => {
    expect(() =>
      cgroupLimitBytes(
        reader({
          '/proc/self/cgroup': '0::/\n',
          '/proc/self/mountinfo': '29 23 0:26 /.. /sys/fs/cgroup rw - cgroup2 cgroup rw\n',
          '/sys/fs/cgroup/memory.max': 'max',
        }),
      ),
    ).toThrow('cannot determine cgroup memory cap');
  });

  it('accepts an uncapped resolvable mount beside an unresolvable mount', () => {
    expect(
      cgroupLimitBytes(
        reader({
          '/proc/self/cgroup': '0::/\n',
          '/proc/self/mountinfo':
            '29 23 0:26 /.. /outside rw - cgroup2 cgroup rw\n30 23 0:26 / /local rw - cgroup2 cgroup rw',
          '/local/memory.max': 'max',
          [V2]: String(16 * GIB),
        }),
      ),
    ).toBeNull();
  });

  it('finds nested and inherited v2 caps through the process mount', () => {
    const files = {
      '/proc/self/cgroup': '0::/tenant/parent/leaf\n',
      '/proc/self/mountinfo': '29 23 0:26 /tenant /sys/fs/cgroup rw - cgroup2 cgroup rw\n',
      '/sys/fs/cgroup/memory.max': 'max',
      '/sys/fs/cgroup/parent/memory.max': String(4 * GIB),
      '/sys/fs/cgroup/parent/leaf/memory.max': 'max',
    };
    expect(cgroupLimitBytes(reader(files))?.bytes).toBe(4 * GIB);
    files['/sys/fs/cgroup/parent/leaf/memory.max'] = String(2 * GIB);
    expect(cgroupLimitBytes(reader(files))?.bytes).toBe(2 * GIB);
  });

  it('finds inherited v1 memory caps on a nonstandard escaped mount', () => {
    expect(
      cgroupLimitBytes(
        reader({
          '/proc/self/cgroup': '4:cpu:/other\n5:memory:/slice/leaf\n',
          '/proc/self/mountinfo':
            '30 23 0:27 / /sys/cgroup\\040memory rw - cgroup cgroup rw,memory\n',
          '/sys/cgroup memory/memory.limit_in_bytes': '9223372036854771712',
          '/sys/cgroup memory/slice/memory.limit_in_bytes': String(4 * GIB),
          '/sys/cgroup memory/slice/leaf/memory.limit_in_bytes': '9223372036854771712',
        }),
      ),
    ).toEqual({ bytes: 4 * GIB, source: 'cgroup v1' });
  });
  it('reads a cgroup v2 limit before a v1 one', () => {
    expect(cgroupLimitBytes(reader({ [V2]: '2147483648\n', [V1]: '999' }))).toEqual({
      bytes: 2147483648,
      source: 'cgroup v2',
    });
  });

  it('falls back to cgroup v1 when v2 is absent', () => {
    expect(cgroupLimitBytes(reader({ [V1]: '4294967296\n' }))).toEqual({
      bytes: 4294967296,
      source: 'cgroup v1',
    });
  });

  for (const [label, files] of [
    ['v2 "max"', { [V2]: 'max\n' }],
    ['v1 absent', {}],
    ['empty', { [V2]: '' }],
    ['nonnumeric', { [V2]: 'limits are hard\n' }],
    ['negative', { [V2]: '-1\n' }],
    ['v1 unbounded sentinel', { [V1]: '9223372036854771712\n' }],
  ] as const) {
    it(`treats ${label} as uncapped`, () => {
      expect(cgroupLimitBytes(reader(files))).toBe(null);
    });
  }
});

describe('planGateWorkers', () => {
  const capped = (mib: number) => ({ bytes: mib * 1024 * 1024, source: 'cgroup v2' });

  it('sizes both worker pools from the cap, leaving room for clang-format', () => {
    const plan = planGateWorkers(
      { reader: reader({}), cpus: 64, totalMemoryBytes: 512 * GIB },
      capped(16 * 1024),
    );
    expect(plan.memoryMiB).toBe(16 * 1024);
    expect(plan.source).toBe('cgroup v2');
    expect(plan.ctestWorkers).toBe(12); // (16 - 4) GiB / 1 GiB
    expect(plan.cmakeBuildWorkers).toBe(8); // (16 - 4) GiB / 1.5 GiB
  });

  it('uses the bounded local fallback when there is no cap', () => {
    const plan = planGateWorkers({
      reader: reader({}),
      cpus: 64,
      totalMemoryBytes: 256 * GIB,
    });
    expect(plan.memoryMiB).toBe(FALLBACK_MIB);
    expect(plan.source).toBe('uncapped fallback');
    expect(plan.ctestWorkers).toBe(4);
    expect(plan.cmakeBuildWorkers).toBe(2);
  });

  it('never exceeds the CPU count', () => {
    const plan = planGateWorkers(
      { reader: reader({}), cpus: 2, totalMemoryBytes: 256 * GIB },
      capped(16 * 1024),
    );
    expect(plan.ctestWorkers).toBe(2);
    expect(plan.cmakeBuildWorkers).toBe(2);
  });

  it('uses the process affinity for the default CPU ceiling on Linux', () => {
    if (process.platform !== 'linux') return;
    const list = readFileSync('/proc/self/status', 'utf8').match(
      /^Cpus_allowed_list:\s*(.+)$/m,
    )?.[1];
    if (!list) throw new Error('missing Linux CPU affinity');
    const ids = list.split(',').flatMap((range) => {
      const [first, last = first] = range.split('-').map(Number);
      return Array.from({ length: last - first + 1 }, (_, i) => first + i);
    });
    if (ids.length < 2) return;
    const script = `
      import { dlopen, FFIType, ptr } from 'bun:ffi';
      import { existsSync, readdirSync } from 'node:fs';
      const symbols = { sched_setaffinity: { args: [FFIType.i32, FFIType.usize, FFIType.ptr], returns: FFIType.i32 } };
      let lib;
      try {
        lib = dlopen('libc.so.6', symbols);
      } catch (error) {
        const musl = existsSync('/lib') && readdirSync('/lib').find((name) => /^ld-musl-.*\\.so\\.1$/.test(name));
        if (!musl) throw error;
        lib = dlopen('/lib/' + musl, symbols);
      }
      const mask = new Uint8Array(${Math.ceil((Math.max(...ids) + 1) / 8)});
      for (const id of ${JSON.stringify(ids.slice(0, 2))}) mask[id >> 3] |= 1 << (id & 7);
      if (lib.symbols.sched_setaffinity(0, mask.length, ptr(mask)) !== 0) throw new Error('sched_setaffinity failed');
      const child = Bun.spawnSync([process.execPath, '-e', "import {planGateWorkers, GIB} from './scripts/lib/mem-budget.ts'; console.log(JSON.stringify(planGateWorkers({}, {bytes: 16 * GIB, source: 'cgroup v2'})))"]);
      if (child.exitCode !== 0) throw new Error(child.stderr.toString());
      process.stdout.write(child.stdout);
    `;
    const result = Bun.spawnSync([process.execPath, '-e', script]);
    expect(result.exitCode).toBe(0);
    const plan = JSON.parse(result.stdout.toString());
    expect(plan.ctestWorkers).toBeLessThanOrEqual(2);
    expect(plan.cmakeBuildWorkers).toBeLessThanOrEqual(2);
  });

  it('keeps one worker on a tiny cap and never plans a negative budget', () => {
    for (const mib of [1, 512, SINGLE_PROCESS_RESERVE_MIB, SINGLE_PROCESS_RESERVE_MIB + 1]) {
      const plan = planGateWorkers(
        { reader: reader({}), cpus: 32, totalMemoryBytes: 256 * GIB },
        capped(mib),
      );
      expect(plan.memoryMiB).toBe(mib);
      expect(plan.ctestWorkers).toBe(1);
      expect(plan.cmakeBuildWorkers).toBe(1);
    }
  });

  it('caps the uncapped fallback below physical memory on a small box', () => {
    const plan = planGateWorkers({
      reader: reader({}),
      cpus: 32,
      totalMemoryBytes: 4 * GIB,
    });
    expect(plan.memoryMiB).toBe(3 * 1024);
    expect(plan.source).toBe('uncapped fallback (physical memory)');
    expect(plan.ctestWorkers).toBe(1);
  });

  it('reports the budget, source and worker counts on one line', () => {
    const plan = planGateWorkers({
      reader: reader({}),
      cpus: 16,
      totalMemoryBytes: 256 * GIB,
    });
    const line = budgetLine(plan);
    expect(line).toContain(`${plan.memoryMiB} MiB`);
    expect(line).toContain(plan.source);
    expect(line).toContain(`ctest=${plan.ctestWorkers}`);
    expect(line).toContain(`cmake=${plan.cmakeBuildWorkers}`);
    expect(budgetLine(plan, '731', '739')).toBe(
      `memory budget ${FALLBACK_MIB} MiB (uncapped fallback), workers ctest=731 cmake=739`,
    );
  });
});

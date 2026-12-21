import { describe, expect, it } from 'bun:test';
import { readFileSync } from 'node:fs';

import { budgetLine, cgroupLimitBytes, planEnv, planWorkers, type Reader } from './mem-budget.ts';

const GIB = 1024 ** 3;
const UNLIMITED = Number.POSITIVE_INFINITY;
const reader =
  (files: Record<string, string>): Reader =>
  (path) =>
    files[path] ?? null;
const v2 = (mounts: string[], files: Record<string, string>, group = '/') =>
  cgroupLimitBytes(
    reader({
      '/proc/self/cgroup': `0::${group}\n`,
      '/proc/self/mountinfo': mounts.join('\n'),
      ...files,
    }),
  );
const LOCAL = '30 23 0:26 / /local rw - cgroup2 cgroup rw';
const OUTSIDE = '29 23 0:26 /.. /outside rw - cgroup2 cgroup rw';

describe('cgroupLimitBytes', () => {
  it('takes the tightest cap of the process cgroup and its ancestors', () => {
    const files: Record<string, string> = {
      '/local/memory.max': 'max',
      '/local/parent/memory.max': String(4 * GIB),
      '/local/parent/leaf/memory.max': 'max\n',
    };
    expect(v2([LOCAL], files, '/parent/leaf')).toBe(4 * GIB);
    files['/local/parent/leaf/memory.max'] = String(2 * GIB);
    expect(v2([LOCAL], files, '/parent/leaf')).toBe(2 * GIB);
  });

  it('reads a cgroup whose name holds a colon, and a bind-mounted subtree', () => {
    expect(v2([LOCAL], { '/local/a/job:1/memory.max': String(GIB) }, '/a/job:1')).toBe(GIB);
    const bind = '30 23 0:26 /a /bind rw - cgroup2 cgroup rw';
    expect(v2([bind], { '/bind/leaf/memory.max': String(GIB) }, '/a/leaf')).toBe(GIB);
  });

  it('takes a name that only begins with two dots for a name', () => {
    expect(v2([LOCAL], { '/local/..workers/memory.max': String(GIB) }, '/..workers')).toBe(GIB);
    const bind = '30 23 0:26 /..workers /bind rw - cgroup2 cgroup rw';
    expect(v2([bind], { '/bind/a/memory.max': String(GIB) }, '/..workers/a')).toBe(GIB);
  });

  it('applies the cap of a mount rooted above the namespace, whatever the mount order', () => {
    for (const mounts of [
      [OUTSIDE, LOCAL],
      [LOCAL, OUTSIDE],
    ]) {
      const files = { '/outside/memory.max': String(2 * GIB), '/local/memory.max': 'max' };
      expect(v2(mounts, files)).toBe(2 * GIB);
      expect(v2(mounts, { '/local/memory.max': String(GIB) })).toBe(GIB);
      expect(v2(mounts, { '/local/memory.max': 'max' })).toBe(UNLIMITED);
    }
  });

  it('refuses to guess when only a mount from outside the namespace is visible', () => {
    expect(() => v2([OUTSIDE], { '/outside/memory.max': 'max' })).toThrow(
      /\/outside is mounted from outside.*Fix: set ULSP_MEMORY_BUDGET_MIB=/,
    );
    // Another group's cap is not ours, wherever it is mounted.
    const sibling = '29 23 0:26 /../sibling /sys/fs/cgroup rw - cgroup2 cgroup rw';
    expect(() => v2([sibling], { '/sys/fs/cgroup/memory.max': String(GIB) })).toThrow('outside');
  });

  it('on a hybrid host reads the v1 hierarchy that owns memory, never the empty v2 one', () => {
    const hybrid = (v1Mount: string, files: Record<string, string>) =>
      cgroupLimitBytes(
        reader({
          '/proc/self/cgroup': '4:cpu:/other\n5:memory:/slice/leaf\n0::/slice/leaf\n',
          '/proc/self/mountinfo': `${LOCAL}\n${v1Mount}\n`,
          ...files,
        }),
      );
    const v1 = '31 23 0:27 / /sys/cgroup\\040mem rw - cgroup cgroup rw,memory';
    expect(
      hybrid(v1, {
        '/sys/cgroup mem/memory.limit_in_bytes': '9223372036854771712',
        '/sys/cgroup mem/slice/memory.limit_in_bytes': String(4 * GIB),
      }),
    ).toBe(4 * GIB);
    expect(() => hybrid('31 23 0:27 /.. /up rw - cgroup cgroup rw,memory', {})).toThrow('/up');
  });

  it('reads no cap where there is no cgroup filesystem', () => {
    expect(cgroupLimitBytes(() => null)).toBe(UNLIMITED);
  });

  it('reads the usual places when the group cannot be found in any mount', () => {
    const v2File = '/sys/fs/cgroup/memory.max';
    const v1File = '/sys/fs/cgroup/memory/memory.limit_in_bytes';
    for (const file of [v2File, v1File])
      expect(cgroupLimitBytes(reader({ [file]: `${2 * GIB}\n` }))).toBe(2 * GIB);
    // Its group is above the only mount.
    const elsewhere = '30 23 0:26 /a /bind rw - cgroup2 cgroup rw';
    expect(v2([elsewhere], { [v2File]: String(GIB) }, '/b')).toBe(GIB);
    // A group that was found answers alone.
    expect(v2([LOCAL], { [v2File]: String(GIB), '/local/memory.max': 'max' })).toBe(UNLIMITED);
  });

  it('treats every spelling of "no limit" as none', () => {
    for (const text of ['max', '', '-1', '0', 'lots', '1.5', '9223372036854771712'])
      expect({ text, limit: v2([LOCAL], { '/local/memory.max': text }) }).toEqual({
        text,
        limit: UNLIMITED,
      });
  });
});

const capped = (gib: number): Reader =>
  reader({
    '/proc/self/cgroup': '0::/\n',
    '/proc/self/mountinfo': LOCAL,
    '/local/memory.max': String(gib * GIB),
  });
const box = { read: () => null, cpus: 16, ramBytes: 33 * GIB, env: {} };

describe('planWorkers', () => {
  it('sizes each pool from the cap', () => {
    expect(planWorkers({ ...box, read: capped(10) })).toEqual({
      memoryMiB: 10240,
      source: 'cgroup cap',
      build: 6,
      ctest: 10,
      aux: 6,
    });
  });

  it('shrinks every pool when the cap tightens and the core count stays put', () => {
    const wide = planWorkers({ ...box, read: capped(10) });
    const tight = planWorkers({ ...box, read: capped(4) });
    expect(wide.aux).toBeGreaterThan(tight.aux);
    expect(wide.build).toBeGreaterThan(tight.build);
    expect(wide.ctest).toBeGreaterThan(tight.ctest);
    expect(tight.aux).toBe(2); // 4096 MiB / 1536 MiB per heavy process.
  });

  it('uses physical memory less headroom when nothing caps it', () => {
    expect(planWorkers(box)).toMatchObject({ memoryMiB: 32 * 1024, build: 16, ctest: 16 });
    expect(planWorkers({ ...box, ramBytes: 8 * GIB })).toMatchObject({ build: 4, ctest: 7 });
    // A cap above the machine's RAM is no cap.
    expect(planWorkers({ ...box, read: capped(64) }).source).toStartWith('physical memory');
  });

  it('never exceeds the cores, and never plans zero workers', () => {
    expect(planWorkers({ ...box, cpus: 2 })).toMatchObject({ build: 2, ctest: 2 });
    expect(planWorkers({ ...box, read: capped(0.5) })).toMatchObject({ memoryMiB: 512, build: 1 });
    for (const ramBytes of [1, GIB / 2, GIB])
      expect(planWorkers({ ...box, ramBytes })).toMatchObject({ build: 1, ctest: 1 });
  });

  it('counts the cores this process may use, not those of the machine', () => {
    if (process.platform !== 'linux') return;
    const list = /^Cpus_allowed_list:\s*(\d+)/m.exec(readFileSync('/proc/self/status', 'utf8'));
    const plan = `import { planWorkers } from ${JSON.stringify(`${import.meta.dir}/mem-budget.ts`)};
      const { build, ctest } = planWorkers({ read: () => null, ramBytes: 2 ** 40, env: {} });
      console.log(build, ctest);`;
    const pinned = ['taskset', '-c', list?.[1] ?? '0', process.execPath, '-e', plan];
    expect(Bun.spawnSync(pinned).stdout.toString()).toBe('1 1\n');
  });

  it('takes ULSP_MEMORY_BUDGET_MIB over detection, and refuses nonsense in it', () => {
    const env = (value: string) => ({ ...box, env: { ULSP_MEMORY_BUDGET_MIB: value } });
    expect(planWorkers(env('3072'))).toMatchObject({ memoryMiB: 3072, build: 2, ctest: 3 });
    for (const bad of ['0', '-4', '8G', '1.5']) expect(() => planWorkers(env(bad))).toThrow(bad);
  });

  it("keeps each of the caller's levels, independently, and reports the one that will run", () => {
    const plan = planWorkers({ ...box, read: capped(10) });
    const caller = { CTEST_PARALLEL_LEVEL: '1' };
    const chosen = planEnv(plan, caller);
    expect(chosen).toEqual({ ULSP_MEMORY_BUDGET_MIB: '10240', CMAKE_BUILD_PARALLEL_LEVEL: '6' });
    expect(budgetLine(plan, { ...caller, ...chosen })).toBe(
      'memory budget 10240 MiB (cgroup cap), workers build=6 ctest=1 aux=6',
    );
  });
});

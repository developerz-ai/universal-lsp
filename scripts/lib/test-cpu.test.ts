import { expect, it } from 'bun:test';
import { existsSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from './cmd.ts';
import { scratchDir } from './scratch.ts';
import { cpuSeconds, readRecords, writeRecord } from './test-cpu.ts';

it("counts a reaped child's CPU, not only this process's", async () => {
  const before = cpuSeconds();
  const child = await run(
    ['bun', '-e', 'const t = Date.now(); while (Date.now() - t < 300) {}'],
    '.',
  );
  expect(child.code).toBe(0);
  expect(cpuSeconds() - before).toBeGreaterThan(0.2);
});

it("reads this run's records, and deletes a file that holds only an earlier run's", () => {
  using scratch = scratchDir('ulsp-test-cpu-');
  const record = (at: number) => ({ file: 'scripts/a.test.ts', name: 'x', cpu: 1, at });
  writeRecord(scratch.dir, record(5));
  writeRecord(scratch.dir, record(20));
  const old = join(scratch.dir, 'old.jsonl');
  writeFileSync(old, `${JSON.stringify(record(1))}\n`);
  expect(readRecords(scratch.dir, 10)).toEqual([record(20)]);
  expect(existsSync(old)).toBe(false);
  expect(readRecords(join(scratch.dir, 'none'), 0)).toEqual([]);
});

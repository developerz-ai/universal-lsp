import { expect, it } from 'bun:test';
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from './cmd.ts';
import { fixture } from './fixture.ts';
import { REPO_ROOT } from './git.ts';
import { scratchDir } from './scratch.ts';
import {
  assertCpuAccounting,
  cpuSeconds,
  RUN_ENV,
  readRecords,
  TestCpuError,
  writeRecord,
} from './test-cpu.ts';

it("counts a reaped child's CPU, not only this process's", async () => {
  const before = cpuSeconds();
  // The child spins until it has burned 0.3 s of CPU itself, however long that takes.
  const spin =
    'const used = () => { const u = process.cpuUsage(); return u.user + u.system; };' +
    'while (used() < 300_000) {}';
  const child = await run(['bun', '-e', spin], '.');
  expect(child.code).toBe(0);
  expect(cpuSeconds() - before).toBeGreaterThanOrEqual(0.3);
});

it('reads the records of one run, and no other', () => {
  using scratch = scratchDir('ulsp-test-cpu-');
  const record = (run: string) => ({ file: 'scripts/a.test.ts', name: 'x', cpu: 1, run });
  writeRecord(scratch.dir, record('this'));
  writeFileSync(join(scratch.dir, 'old.jsonl'), `${JSON.stringify(record('earlier'))}\n`);
  expect(readRecords(scratch.dir, 'this')).toEqual([record('this')]);
  expect(readRecords(join(scratch.dir, 'none'), 'this')).toEqual([]);
});

it('refuses a platform where it cannot count a child, rather than count part of a test', () => {
  expect(() => assertCpuAccounting('win32')).toThrow(TestCpuError);
  expect(() => assertCpuAccounting('linux')).not.toThrow();
  expect(() => assertCpuAccounting('darwin')).not.toThrow();
});

it('fails a test that overlaps another (test.concurrent), whose CPU it cannot tell apart', async () => {
  const fx = await fixture({
    'c.test.ts': [
      "import { test } from 'bun:test';",
      "test.concurrent('one', async () => { await Bun.sleep(20); });",
      "test.concurrent('two', async () => { await Bun.sleep(20); });",
      '',
    ].join('\n'),
  });
  try {
    const preload = join(REPO_ROOT, 'scripts/lib/test-cpu-preload.ts');
    const ran = await run(['bun', 'test', '--preload', preload, './c.test.ts'], fx.root, {
      ...process.env,
      [RUN_ENV]: 'a-test-of-the-preload',
    });
    expect(ran.code).not.toBe(0);
    expect(ran.stdout + ran.stderr).toContain('test.concurrent');
  } finally {
    fx.dispose();
  }
});

import { describe, expect, it } from 'bun:test';
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import type { Test } from './ctest-list.ts';
import { scratchDir } from './scratch.ts';
import { finishRun, lastFailed, lastRun, startRun, testTimes } from './test-run.ts';
import type { Verdict } from './test-runner.ts';

const test = (name: string) => ({ name, suite: 'a_test' }) as Test;
const passed = (name: string, wall: number): Verdict => ({
  test: test(name),
  outcome: 'passed',
  wall,
  cpu: wall * 2,
});

describe('what a run leaves in its tree', () => {
  it('is its tests and their cost, until the next one starts', () => {
    using build = scratchDir('ulsp-test-run-');
    startRun(build.dir);
    finishRun(build.dir, [passed('a_test.A.t', 0.5)]);
    expect(lastRun(build.dir)).toEqual([{ test: test('a_test.A.t'), wall: 0.5, cpu: 1 }]);
    startRun(build.dir);
    expect(() => lastRun(build.dir)).toThrow('its last run was cut short, or a test failed');
  });

  it('is no run to judge when a test failed', () => {
    using build = scratchDir('ulsp-test-run-');
    startRun(build.dir);
    finishRun(build.dir, [{ ...passed('a_test.A.t', 0.5), outcome: 'failed' }]);
    expect(() => lastRun(build.dir)).toThrow('bun run scripts/ctest.ts');
    expect(lastFailed(build.dir)).toEqual(['a_test.A.t']);
  });

  it("drops ctest's own list of failures: its --rerun-failed would run another run's", () => {
    using build = scratchDir('ulsp-test-run-');
    const list = join(build.dir, 'Testing/Temporary/LastTestsFailed.log');
    mkdirSync(join(list, '..'), { recursive: true });
    writeFileSync(list, '3:a_test.A.t\n');
    startRun(build.dir);
    expect(existsSync(list)).toBe(false);
  });

  it('is what each test last took, in whichever run', () => {
    using build = scratchDir('ulsp-test-run-');
    expect(testTimes(build.dir).size).toBe(0);
    startRun(build.dir);
    finishRun(build.dir, [passed('a_test.A.t', 1), passed('a_test.A.u', 2)]);
    startRun(build.dir);
    finishRun(build.dir, [passed('a_test.A.u', 3)]);
    expect(Object.fromEntries(testTimes(build.dir))).toEqual({ 'a_test.A.t': 1, 'a_test.A.u': 3 });
    writeFileSync(join(build.dir, 'Testing/times.json'), '{');
    expect(() => testTimes(build.dir)).toThrow('Fix: delete it');
  });
});

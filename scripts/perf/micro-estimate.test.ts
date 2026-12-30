import { describe, expect, it } from 'bun:test';
import { existsSync, realpathSync, writeFileSync } from 'node:fs';
import { isAbsolute, join, relative, sep } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import {
  likelyRefused,
  MicroBuildError,
  measureArchivedBase,
  refusedOnPins,
  verdictOf,
} from './micro-estimate.ts';

const pin = (value: number, tolerance = 0.03) => ({ value, tolerance, better: 'lower' as const });
const judge = (base: number, now: number, pinned: number, repinned = pinned) =>
  likelyRefused({ 'k.x': base }, { 'k.x': now }, { 'k.x': pin(pinned) }, { 'k.x': pin(repinned) });

describe('the estimate of the Micro gate', () => {
  it("moves the runner's pin by the ratio measured here, either way", () => {
    expect(judge(1000, 1020, 5000)).toEqual([]);
    expect(judge(1000, 1050, 5000)).toEqual([
      'k.x: 1000 at the base, 1050 now; 5.0% from its pin, 3.0% allowed',
    ]);
    expect(judge(1000, 900, 5000)[0]).toContain('-10.0% from its pin');
  });

  it('accepts a moved count whose pin moved with it, and refuses a pin moved alone', () => {
    expect(judge(1000, 1050, 5000, 5250)).toEqual([]);
    expect(judge(1000, 1000, 5000, 5250)).toHaveLength(1);
  });

  it('names a kernel with no pin, and judges none it cannot compare', () => {
    expect(likelyRefused({}, { 'new.x': 5 }, {}, {})).toEqual([
      'new.x: no pin in bench/baselines/micro.json',
    ]);
    expect(likelyRefused({}, { 'new.x': 5 }, {}, { 'new.x': pin(9) })).toEqual([]);
  });

  it('refuses an allocation where there was none', () => {
    expect(judge(0, 0, 0)).toEqual([]);
    expect(judge(0, 3, 0)).toHaveLength(1);
  });
});

describe("on the runner's own toolchain", () => {
  const pins = {
    corpus: 'micro',
    box: 'ci',
    toolchain: 'gcc 15.2.0',
    metrics: { 'k.x': pin(1000) },
  };
  const now = (count: number, toolchain = 'gcc 15.2.0') => ({
    toolchain,
    metrics: { 'k.x': count },
  });

  it('compares with the pin directly, as micro.yml does, with no ratio', () => {
    // The ratio would read 980 -> 1020 as +4.1% from the pin; CI counts 1020, +2%.
    expect(judge(980, 1020, 1000)).toHaveLength(1);
    expect(refusedOnPins(now(1020), pins)).toEqual([]);
    expect(refusedOnPins(now(1040), pins)).toEqual(['k.x: 1040 against its pin 1000, regressed']);
  });

  it('fails only on a direct comparison; a ratio from another compiler is advice', async () => {
    const ratio = async () => ['ratio line'];
    expect(await verdictOf(now(1040), pins, ratio)).toEqual({
      binding: true,
      refused: ['k.x: 1040 against its pin 1000, regressed'],
    });
    expect(await verdictOf(now(1040, 'gcc 16.1.0'), pins, ratio)).toEqual({
      binding: false,
      refused: ['ratio line'],
    });
  });

  it('reports no estimate when the archived base benchmark cannot build', async () => {
    const ratio = async () => {
      throw new MicroBuildError('archived-base', 1);
    };
    expect(await verdictOf(now(1020, 'gcc 13.3.0'), pins, ratio)).toEqual({
      unavailable:
        'cmake --build --preset perf --target engine_micro_bench in archived-base exited 1',
    });
    expect(await verdictOf(now(1040), pins, ratio)).toEqual({
      binding: true,
      refused: ['k.x: 1040 against its pin 1000, regressed'],
    });
  });

  it('does not treat an unexpected comparison failure as a base build failure', async () => {
    const broken = new Error('invalid base counts');
    await expect(
      verdictOf(now(1020, 'gcc 13.3.0'), pins, async () => {
        throw broken;
      }),
    ).rejects.toBe(broken);
  });

  it('reports an unavailable estimate after the archived configure step fails', async () => {
    // A child keeps a configure helper's process.exit from ending the test runner.
    const done = await run([
      'bun',
      '-e',
      `import { measureArchivedBase, verdictOf } from ${JSON.stringify(join(import.meta.dir, 'micro-estimate.ts'))};
       const now = ${JSON.stringify(now(1020, 'gcc 13.3.0'))};
       const pins = ${JSON.stringify(pins)};
       const verdict = await verdictOf(now, pins, async () => {
         await measureArchivedBase('fixture-base', async (_, tree) => {
           await Bun.write(tree + '/CMakePresets.json', JSON.stringify({ version: 3, configurePresets: [] }));
         });
         throw new Error('the missing preset unexpectedly configured');
       });
       console.log(JSON.stringify(verdict));`,
    ]);
    expect(done.stderr).toContain('perf');
    expect(done.code).toBe(0);
    const verdict = JSON.parse(done.stdout);
    expect(verdict.unavailable).toContain('cmake --preset perf');
    expect(verdict.unavailable).toContain('exited 1');
  });
});

it('stages archived tests outside the checkout and disposes them on build failure', async () => {
  const archivedTest = 'archived.test.ts';
  let staged: string | undefined;
  const buildFailure = new MicroBuildError('fixture base', 1);
  await expect(
    measureArchivedBase(
      'base-commit',
      async (commit, tree) => {
        expect(commit).toBe('base-commit');
        const fromCheckout = relative(realpathSync(REPO_ROOT), realpathSync(tree));
        expect(isAbsolute(fromCheckout) || fromCheckout.startsWith(`..${sep}`)).toBe(true);
        staged = tree;
        writeFileSync(join(tree, archivedTest), 'export {};');
      },
      async (tree) => {
        expect(tree).toBe(staged);
        expect(existsSync(join(tree, archivedTest))).toBe(true);
        throw buildFailure;
      },
    ),
  ).rejects.toBe(buildFailure);
  expect(staged && existsSync(staged)).toBe(false);
});

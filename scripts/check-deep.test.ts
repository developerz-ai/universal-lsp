import { expect, it, setDefaultTimeout } from 'bun:test';

import { runStubbed } from './lib/stub-checkout.ts';

setDefaultTimeout(60_000);

/** `bin/check --deep --group <job>`: all that a job of deep.yml runs. */
const deep = (group: string) => runStubbed(['bin/check', '--deep', '--group', group]);

it('runs the steps of one job of deep.yml, and does not call that the deep run', async () => {
  const tsan = await deep('tsan');
  expect(tsan).toMatchObject({ code: 0 });
  expect(tsan.calls).toEqual([
    'cmake --preset tsan',
    'cmake --build --preset tsan',
    'ctest --preset tsan -L concurrency --show-only=json-v1',
    'suite',
  ]);
  expect(tsan.stdout).toContain('tsan green; NOT the whole deep run');
});

it('is red where a program is missing, before it does anything: `bin/check` leaves that out with a warning', async () => {
  for (const bare of [await deep('oldest-gcc'), await runStubbed(['bin/check', '--deep'])]) {
    expect(bare).toMatchObject({ code: 1, calls: [] });
    expect(bare.stderr).toContain('g++-13 is not installed');
    // What is left out on purpose, on every machine, is no reason.
    expect(bare.stderr).not.toContain('rust-analyzer');
    expect(bare.stdout).not.toContain('green');
  }
});

it('names the jobs there are for one that is not', async () => {
  const typo = await deep('fuzz');
  expect(typo).toMatchObject({ code: 2, calls: [] });
  expect(typo.stderr).toMatch(/no job 'fuzz': answers, .*fuzz-1, fuzz-2, fuzz-3/);
});

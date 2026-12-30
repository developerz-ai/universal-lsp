import { expect, it, setDefaultTimeout } from 'bun:test';
import {
  chmodSync,
  cpSync,
  existsSync,
  mkdirSync,
  readFileSync,
  symlinkSync,
  writeFileSync,
} from 'node:fs';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';
import { HELD_ENV } from './lib/tree-lock.ts';

setDefaultTimeout(60_000);

/**
 * `bin/check --deep --group <job>`, all that a job of deep.yml runs, in a copy of this checkout
 * whose programs write down how they were called. Nothing but those is on the PATH.
 */
async function deep(group: string) {
  using scratch = scratchDir('ulsp-check-deep-');
  const root = scratch.dir;
  for (const path of ['bin', 'scripts', 'CMakePresets.json', 'package.json'])
    cpSync(`${REPO_ROOT}/${path}`, join(root, path), { recursive: true });
  for (const path of ['node_modules', 'third_party', 'plugins'])
    symlinkSync(`${REPO_ROOT}/${path}`, join(root, path));
  const stubs = join(root, 'stubs');
  mkdirSync(stubs);
  for (const bin of ['bash', 'dirname', 'env', 'git'])
    symlinkSync(Bun.which(bin) as string, join(stubs, bin));
  symlinkSync(process.execPath, join(stubs, 'bun'));
  const tests = JSON.stringify({ tests: [{ name: 'suite', command: [join(stubs, 'suite')] }] });
  for (const [name, body] of [
    ['cmake', ''],
    ['ctest', `echo '${tests}'`],
    ['suite', ''],
  ] as const) {
    writeFileSync(join(stubs, name), `#!/bin/sh\necho "${name} $*" >> "${root}/calls"\n${body}\n`);
    chmodSync(join(stubs, name), 0o755);
  }
  const env = { PATH: stubs, HOME: root, [HELD_ENV]: '', ULSP_MEMORY_BUDGET_MIB: '1536' };
  const result = await run(['bin/check', '--deep', '--group', group], root, env);
  const calls = join(root, 'calls');
  return {
    ...result,
    calls: existsSync(calls) ? readFileSync(calls, 'utf8').trim().split('\n') : [],
  };
}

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

it('is red where a program is missing, which `bin/check` leaves out with a warning', async () => {
  const bare = await deep('oldest-gcc');
  expect(bare).toMatchObject({ code: 1, calls: [] });
  expect(bare.stderr).toContain('g++-13 is not installed');
});

it('names the jobs there are for one that is not', async () => {
  const typo = await deep('fuzz');
  expect(typo).toMatchObject({ code: 2, calls: [] });
  expect(typo.stderr).toMatch(/no job 'fuzz': answers, .*fuzz-1, fuzz-2, fuzz-3/);
});

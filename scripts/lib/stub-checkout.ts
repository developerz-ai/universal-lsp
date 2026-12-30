/** For the tests of bin/dev and bin/check: a copy of this checkout in which nothing real can run. */
import {
  chmodSync,
  cpSync,
  existsSync,
  mkdirSync,
  readFileSync,
  symlinkSync,
  writeFileSync,
} from 'node:fs';
import { dirname, join } from 'node:path';

import { type RunResult, run } from './cmd.ts';
import { REPO_ROOT } from './git.ts';
import { scratchDir } from './scratch.ts';
import { HELD_ENV } from './tree-lock.ts';

/**
 * Runs `argv` in such a copy, with `files` written into it, and returns what cmake, ctest and the
 * one suite that ctest lists were called with. Nothing but those is on the PATH.
 */
export async function runStubbed(
  argv: string[],
  files: Record<string, string> = {},
): Promise<RunResult & { calls: string[] }> {
  using scratch = scratchDir('ulsp-stubbed-');
  const root = scratch.dir;
  for (const path of ['bin', 'scripts', 'CMakePresets.json', 'package.json'])
    cpSync(`${REPO_ROOT}/${path}`, join(root, path), { recursive: true });
  for (const path of ['node_modules', 'third_party', 'plugins'])
    symlinkSync(`${REPO_ROOT}/${path}`, join(root, path));
  for (const [path, text] of Object.entries(files)) {
    mkdirSync(dirname(join(root, path)), { recursive: true });
    writeFileSync(join(root, path), text);
  }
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
  const result = await run(argv, root, env);
  const calls = join(root, 'calls');
  return {
    ...result,
    calls: existsSync(calls) ? readFileSync(calls, 'utf8').trim().split('\n') : [],
  };
}

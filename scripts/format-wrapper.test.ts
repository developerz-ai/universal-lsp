import { expect, test } from 'bun:test';
import { chmodSync, writeFileSync } from 'node:fs';
import { delimiter, join } from 'node:path';

import { scratchDir } from './lib/scratch.ts';

test('bin/fmt forwards check, write and path arguments unchanged', () => {
  using scratch = scratchDir('ulsp-fmt-');
  const fake = join(scratch.dir, 'bun');
  writeFileSync(fake, '#!/bin/sh\nprintf "%s\\n" "$@"\n');
  chmodSync(fake, 0o755);
  for (const args of [[], ['--check'], ['--check', 'analysis/source with spaces.cpp']]) {
    const result = Bun.spawnSync(['bash', join(import.meta.dir, '../bin/fmt'), ...args], {
      env: { ...process.env, PATH: `${scratch.dir}${delimiter}${process.env.PATH}` },
    });
    expect(result.exitCode).toBe(0);
    expect(result.stdout.toString()).toBe(`${['run', 'scripts/format.ts', ...args].join('\n')}\n`);
  }
});

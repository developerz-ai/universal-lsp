import { expect, it } from 'bun:test';
import { readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { createCheckLog } from './check-log.ts';
import { scratchDir } from './scratch.ts';

it('writes to the initially opened log even when its name is reused', () => {
  const root = scratchDir('ulsp-checklog-').dir;
  try {
    using log = createCheckLog(root, 'check.log');
    expect(() => createCheckLog(root, 'check.log')).toThrow();
    const path = join(root, log.path);
    const saved = join(root, 'original.log');
    log.write('first');
    renameSync(path, saved);
    writeFileSync(path, 'other');
    log.write('second');
    expect(readFileSync(path, 'utf8')).toBe('other');
    expect(readFileSync(saved, 'utf8')).toBe('# bin/check log 1\nfirst\nsecond\n');
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

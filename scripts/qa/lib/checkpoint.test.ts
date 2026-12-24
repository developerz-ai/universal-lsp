import { afterEach, beforeEach, expect, it } from 'bun:test';
import { mkdirSync, mkdtempSync, rmSync, utimesSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { checkpointAfter, checkpointAt } from './checkpoint.ts';
import { QaError } from './stats.ts';

let home = '';
beforeEach(() => {
  home = mkdtempSync(join(tmpdir(), 'ulsp-qa-'));
  mkdirSync(join(home, 'ulsp', 'abc'), { recursive: true });
});
afterEach(() => rmSync(home, { recursive: true, force: true }));

const write = (seconds: number, file = 'index.ulix') => {
  const path = join(home, 'ulsp', 'abc', file);
  writeFileSync(path, '');
  utimesSync(path, seconds, seconds);
};

it('is the time of the checkpoint itself, not of what is written beside it', () => {
  expect(checkpointAt(home)).toBe(0);
  write(100);
  write(900, 'index.ulix.tmp');
  write(900, 'writer.lock');
  expect(checkpointAt(home)).toBe(100_000);
});

it('waits for one that is newer than the last save', async () => {
  write(100);
  let looks = 0;
  await checkpointAfter(home, 200_000, async () => {
    if (++looks === 3) write(201);
  });
  expect(looks).toBe(3);
});

it('says so when none comes, instead of reading at another point', async () => {
  write(100);
  await expect(checkpointAfter(home, 200_000, async () => {})).rejects.toThrow(QaError);
});

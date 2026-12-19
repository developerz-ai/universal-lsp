import { describe, expect, it } from 'bun:test';
import { existsSync, mkdtempSync, readFileSync, rmSync, utimesSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { LOCK_STALE_MS, takeLock } from './pr-lock.ts';

const inTmp = (body: (path: string) => void) => {
  const dir = mkdtempSync(join(tmpdir(), 'ulsp-pr-lock-'));
  try {
    body(join(dir, 'tmp', 'pr-reply-7.lock'));
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
};

describe('takeLock', () => {
  it('takes a free lock, says who holds it, and gives it back', () =>
    inTmp((path) => {
      const lock = takeLock(path, Date.now());
      if (!('release' in lock)) throw new Error('not taken');
      expect(JSON.parse(readFileSync(path, 'utf8')).pid).toBe(process.pid);
      lock.release();
      expect(existsSync(path)).toBe(false);
    }));

  it('refuses while another run holds it, and names the holder', () =>
    inTmp((path) => {
      const first = takeLock(path, Date.now());
      const second = takeLock(path, Date.now());
      expect(second).toEqual({ heldBy: readFileSync(path, 'utf8').trim() });
      if ('release' in first) first.release();
    }));

  it('takes over a lock older than an hour: its run died without its finally', () =>
    inTmp((path) => {
      const old = takeLock(path, Date.now());
      expect('release' in old).toBe(true);
      writeFileSync(path, '{"pid":1,"started":"long ago"}');
      const then = new Date(Date.now() - LOCK_STALE_MS - 1_000);
      utimesSync(path, then, then);
      const lock = takeLock(path, Date.now());
      if (!('release' in lock)) throw new Error(`still held by ${lock.heldBy}`);
      expect(JSON.parse(readFileSync(path, 'utf8')).pid).toBe(process.pid);
      lock.release();
    }));
});

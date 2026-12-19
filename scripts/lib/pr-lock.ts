/**
 * One `bin/pr reply` per pull request at a time. Two runs could both look for a reply's
 * marker before either posts, and both post it; the lock makes the second one refuse.
 */
import { mkdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { dirname } from 'node:path';

import { PrError } from './gh.ts';

/** A run holds the lock for minutes; one older than this died without releasing it. */
export const LOCK_STALE_MS = 3_600_000;

export function takeLock(path: string, now: number): { release(): void } | { heldBy: string } {
  mkdirSync(dirname(path), { recursive: true });
  for (let attempt = 0; attempt < 2; attempt++) {
    try {
      const holder = { pid: process.pid, started: new Date(now).toISOString() };
      writeFileSync(path, `${JSON.stringify(holder)}\n`, { flag: 'wx' });
      return { release: () => rmSync(path, { force: true }) };
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code !== 'EEXIST') throw error;
    }
    if (now - statSync(path).mtimeMs < LOCK_STALE_MS)
      return { heldBy: readFileSync(path, 'utf8').trim() };
    rmSync(path, { force: true });
  }
  throw new PrError(`${path}: another run took the lock while this one took over a stale one`);
}

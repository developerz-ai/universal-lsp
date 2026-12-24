/** The checkpoints of a server with a cache of its own: when its state is the same twice. */
import { readdirSync, statSync } from 'node:fs';
import { join } from 'node:path';

import { QaError } from './stats.ts';

/** WorkspaceIndex::checkpoint_interval, and what writing one takes on a busy machine. */
const DUE_MS = 5 * 60_000 + 60_000;
const LOOK_EVERY_MS = 500;

/** When the newest checkpoint under `cacheHome` was written, ms since the epoch; 0: none is. */
export function checkpointAt(cacheHome: string): number {
  let newest = 0;
  for (const file of readdirSync(cacheHome, { recursive: true, encoding: 'utf8' })) {
    if (!/(^|[\\/])index\.ulix$/.test(file)) continue;
    newest = Math.max(
      newest,
      statSync(join(cacheHome, file), { throwIfNoEntry: false })?.mtimeMs ?? 0,
    );
  }
  return newest;
}

/**
 * Waits for a checkpoint written after `since`, the last save. What a server holds grows from
 * one to the next (2 to 4 MiB of replaced rows here), and doubles in part while it writes one:
 * two readings of its heap can be compared only right after one.
 */
export async function checkpointAfter(
  cacheHome: string,
  since: number,
  sleep: (ms: number) => Promise<unknown> = Bun.sleep,
): Promise<void> {
  for (let waited = 0; waited <= DUE_MS; waited += LOOK_EVERY_MS) {
    if (checkpointAt(cacheHome) > since) return;
    await sleep(LOOK_EVERY_MS);
  }
  throw new QaError(`no checkpoint in ${DUE_MS / 60_000} minutes after a save`);
}

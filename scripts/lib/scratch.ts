/** Temporary directories that go away however the script ends, SIGKILL aside. */
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { stopOnSignals } from './cmd.ts';
import { warn } from './log.ts';

const live = new Set<string>();
let listening = false;
const remove = (dir: string) => {
  rmSync(dir, { recursive: true, force: true });
  live.delete(dir);
};

/**
 * Windows removes no file that a process holds open: one that a test left running, a virus scan.
 * What was done in the directory is not lost for that: it is tried again on the way out.
 */
const removeOrKeep = (dir: string) => {
  try {
    remove(dir);
  } catch {}
};

/** Removes whatever is still open: on the way out, and when a test run ends (scratch-preload.ts). */
export function removeRest() {
  for (const dir of live)
    try {
      remove(dir);
    } catch (error) {
      warn(`${dir} is left behind: ${(error as Error).message}`);
    }
}

export interface Scratch extends Disposable {
  readonly dir: string;
}

/**
 * A new private directory, gone with its `using` scope. Without one, as a test's `beforeEach`
 * or a helper takes it, it goes when the script or the test run ends.
 * `process.exit` and a signal run no `finally`, and an interrupted run used to leave
 * a copied corpus behind: whatever is still open then is removed on the way out.
 */
export function scratchDir(prefix: string, parent: string = tmpdir()): Scratch {
  if (!listening) {
    listening = true;
    stopOnSignals();
    process.once('exit', removeRest);
  }
  const dir = mkdtempSync(join(parent, prefix));
  live.add(dir);
  return { dir, [Symbol.dispose]: () => removeOrKeep(dir) };
}

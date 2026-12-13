/** Temporary directories that go away however the script ends, SIGKILL aside. */
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { stopOnSignals } from './cmd.ts';

const live = new Set<string>();
let listening = false;
const remove = (dir: string) => {
  live.delete(dir);
  rmSync(dir, { recursive: true, force: true });
};

export interface Scratch extends Disposable {
  readonly dir: string;
}

/**
 * A new private directory, gone with its `using` scope.
 * `process.exit` and a signal run no `finally`, and an interrupted run used to leave
 * a copied corpus behind: whatever is still open then is removed on the way out.
 */
export function scratchDir(prefix: string, parent: string = tmpdir()): Scratch {
  if (!listening) {
    listening = true;
    stopOnSignals();
    process.once('exit', () => {
      for (const dir of live) remove(dir);
    });
  }
  const dir = mkdtempSync(join(parent, prefix));
  live.add(dir);
  return { dir, [Symbol.dispose]: () => remove(dir) };
}

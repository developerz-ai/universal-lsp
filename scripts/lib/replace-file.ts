/** A file put in the place of whatever has its name. */
import { mkdirSync, renameSync, writeFileSync } from 'node:fs';
import { basename, dirname, join } from 'node:path';

import { scratchDir } from './scratch.ts';

/**
 * `content` at `path`, whole or not at all. What had that name is replaced and not written through: of a
 * link the file that it leads to, of a file its other names stay as they are.
 */
export function replaceFile(path: string, content: Uint8Array): void {
  mkdirSync(dirname(path), { recursive: true });
  using staging = scratchDir('.new-', dirname(path));
  const staged = join(staging.dir, basename(path));
  writeFileSync(staged, content);
  renameSync(staged, path);
}

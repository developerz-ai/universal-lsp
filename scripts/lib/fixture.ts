/** Build a throwaway file tree for a guard's own test. Guards read the repo, so
 *  testing one means giving it a repo to read. */
import { join } from 'node:path';
import { scratchDir } from './scratch.ts';

export interface Fixture {
  root: string;
  /** Sooner than the end of the test run, which removes it anyway. */
  dispose(): void;
}

export async function fixture(files: Record<string, string>): Promise<Fixture> {
  const scratch = scratchDir('ulsp-guard-');
  for (const [rel, content] of Object.entries(files)) {
    await Bun.write(join(scratch.dir, rel), content);
  }
  return { root: scratch.dir, dispose: scratch[Symbol.dispose] };
}

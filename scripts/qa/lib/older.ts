/** The binary that `--against` names: a file, or a published version, installed for one run alone. */
import { existsSync } from 'node:fs';
import { resolve } from 'node:path';

import { step } from '../../lib/log.ts';
import { INSTALL_SCRIPT, runInstaller, SmokeError } from '../../release/install-smoke.ts';
import { QaError } from './stats.ts';

/**
 * `dir` is where a version goes. From here on no ulsp of this process looks for a newer release: an
 * installed one puts that in its own place, and the run would hold the new one to itself.
 */
export async function olderUlsp(against: string, dir: string): Promise<string> {
  process.env.ULSP_NO_UPDATE_CHECK = '1';
  const [, version] = /^v?(\d+\.\d+\.\d+)$/.exec(against) ?? [];
  if (version === undefined) {
    if (!existsSync(against))
      throw new QaError(`--against ${against}: no such file, and no version as 1.7.0 is`);
    return resolve(against);
  }
  step(`installing ulsp ${version}`);
  try {
    const script = `scripts/install/${INSTALL_SCRIPT}`;
    return await runInstaller(script, dir, ['--version', `v${version}`]);
  } catch (error) {
    if (error instanceof SmokeError) throw new QaError(error.message);
    throw error;
  }
}

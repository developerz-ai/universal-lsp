/**
 * Shared shape for repo guards. One rule per file under scripts/lint/, each with
 * its own test — a guard that silently matches nothing is worse than no guard.
 *
 * Every finding names the value, the seam, and the fix. CI output is a prompt:
 * "bad vocabulary" costs the next agent a turn; the sentence below does not.
 */
import { Glob } from 'bun';

import { REPO_ROOT } from './git.ts';

export interface Finding {
  file: string;
  line: number;
  message: string;
}

export interface Guard {
  name: string;
  /** One line, shown in the gate output. */
  describe: string;
  run(): Promise<Finding[]>;
}

export function formatFinding(f: Finding): string {
  return `${f.file}:${f.line} ${f.message}`;
}

/** Read a file as lines, 1-indexed by position in the returned array + 1, CRLF or not. */
export async function lines(path: string): Promise<string[]> {
  return (await Bun.file(path).text()).split(/\r?\n/);
}

/**
 * Every guard under scripts/lint/, DISCOVERED rather than listed: a registry is a
 * file somebody has to remember to update. Tests and `-allowlist.ts` data are not
 * guards; any other file there must export run().
 */
export async function loadGuards(root: string = REPO_ROOT): Promise<Guard[]> {
  const guards: Guard[] = [];
  for await (const rel of new Glob('*.ts').scan({ cwd: `${root}/scripts/lint` })) {
    if (rel === 'index.ts' || rel.endsWith('.test.ts') || rel.endsWith('-allowlist.ts')) continue;
    const mod = await import(`${root}/scripts/lint/${rel}`);
    if (typeof mod.run !== 'function') {
      throw new Error(`scripts/lint/${rel} exports no run() — every guard file is a guard.`);
    }
    guards.push({ name: mod.name ?? rel, describe: mod.describe ?? '', run: mod.run });
  }
  return guards.sort((a, b) => a.name.localeCompare(b.name));
}

/**
 * A script or a test takes its temporary directory from `scratchDir` (scripts/lib/scratch.ts),
 * which removes it however the script or the test run ends. A bare `mkdtemp` lives as long as
 * the line that removes it is reached: 3,400 directories of two test helpers lay in one /tmp.
 *
 * SCANNED: TypeScript under scripts/ and bench/, comments stripped. The bindings' tests ship
 * with graph-lite and may import nothing of this repository's scripts.
 *
 * Fix: `using scratch = scratchDir('name-')`, or `scratchDir('name-').dir` where a scope does
 * not fit.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{scripts,bench}/**/*.ts';

/** Repo-relative files that may call it, and why. */
export const ALLOWLIST: Record<string, string> = {
  'scripts/lib/scratch.ts': 'the helper itself',
  'scripts/qa/corpus.ts': 'publishes a directory it must keep, and removes it itself on failure',
};

export const name = 'scratch-dirs';
export const describe = 'a temporary directory comes from scratchDir, which removes it';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (rel in ALLOWLIST) continue;
    stripComments(tree.text(rel)).forEach((line, index) => {
      if (!/\bmkdtemp(?:Sync)?\(/.test(line)) return;
      findings.push({
        file: rel,
        line: index + 1,
        message:
          'a bare `mkdtemp` is left behind when the test fails or the script is stopped. ' +
          "Use scratchDir('name-') of scripts/lib/scratch.ts. Guard: scripts/lint/scratch-dirs.ts",
      });
    });
  }
  return findings;
}

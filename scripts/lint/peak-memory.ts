/**
 * The most memory a process has held never goes down. scripts/ctest.ts runs many tests in one
 * process, so a test that compares the peak before and after its work sees nothing below what a
 * neighbour once held: it passes, and not even `--shuffle` tells. Such a suite is ISOLATED.
 *
 * SCANNED: every ulsp_add_test under tests/, and the sources it names.
 * Fix: ISOLATED "<why>" in the registration, or count what was allocated instead
 * (tests/engine/perf/counted_alloc.hpp).
 */
import { statSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const SUITE = /\bulsp_add_test\s*\(\s*(\w+)([^)]*)\)/gi;
const PEAK = /\b(?:ru_maxrss|VmHWM|PeakWorkingSetSize)\b/;

export const name = 'peak-memory';
export const describe = "a suite that reads its process's peak memory shares it with no other test";

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const file of tree.files('tests/**/CMakeLists.txt')) {
    const text = tree.text(file).replace(/#.*/g, '');
    for (const { 1: suite = '', 2: args = '', index } of text.matchAll(SUITE)) {
      const words = args.split(/[\s"]+/).filter(Boolean);
      if (words.includes('ISOLATED')) continue;
      for (const word of words) {
        const path = join(dirname(file), word);
        if (!statSync(join(root, path), { throwIfNoEntry: false })?.isFile()) continue;
        if (!PEAK.test(tree.text(path).replace(/\/\/.*/g, ''))) continue;
        findings.push({
          file,
          line: text.slice(0, index).split('\n').length,
          message:
            `ulsp_add_test(${suite}): ${word} reads the most memory its process has held, which a ` +
            'test before it may have raised: a rise would go unseen. Add ISOLATED "<why>". ' +
            'Guard: scripts/lint/peak-memory.ts',
        });
      }
    }
  }
  return findings;
}

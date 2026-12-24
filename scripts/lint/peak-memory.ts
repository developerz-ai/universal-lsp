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
import { dirname } from 'node:path';
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

const SUITE = /\bulsp_add_test\(\s*(\w+)([^)]*)\)/g;
const PEAK = /\b(?:ru_maxrss|VmHWM|PeakWorkingSetSize)\b/;

export const name = 'peak-memory';
export const describe = "a suite that reads its process's peak memory shares it with no other test";

const read = async (path: string, comment: RegExp): Promise<string> =>
  (await Bun.file(path).text()).replace(comment, '');

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const file of new Glob('tests/**/CMakeLists.txt').scan({ cwd: root })) {
    const text = await read(`${root}/${file}`, /#.*/g);
    for (const { 1: suite = '', 2: args = '', index } of text.matchAll(SUITE)) {
      const words = args.split(/[\s"]+/).filter(Boolean);
      if (words.includes('ISOLATED')) continue;
      for (const word of words) {
        const path = `${root}/${dirname(file)}/${word}`;
        if (!statSync(path, { throwIfNoEntry: false })?.isFile()) continue;
        if (!PEAK.test(await read(path, /\/\/.*/g))) continue;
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

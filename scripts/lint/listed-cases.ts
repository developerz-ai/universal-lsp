/**
 * A suite whose cases are a list it reads as it runs (`ValuesIn`: every language, every plugin)
 * has its tests listed when it is linked. The dev tree links tests to shared libraries and does
 * not link one again when only a library changed, so a new language would be no new test, and
 * nothing would say so. LISTED_CASES on the registration links that suite again.
 *
 * A guard and not a check in CMake: that runs at a configure, and an edit of the suite's source
 * alone brings none.
 *
 * SCANNED: every ulsp_add_test under tests/, and the sources it names.
 * Fix: add LISTED_CASES to the registration, or remove it where no source has a list.
 */
import { statSync } from 'node:fs';
import { dirname } from 'node:path';
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

const SUITE = /\bulsp_add_test\(\s*(\w+)([^)]*)\)/g;
const LIST = /\bValuesIn\s*\(/;

export const name = 'listed-cases';
export const describe = 'a suite whose cases are a list is linked again with the libraries';

const read = async (path: string, comment: RegExp): Promise<string> =>
  (await Bun.file(path).text()).replace(comment, '');

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const file of new Glob('tests/**/CMakeLists.txt').scan({ cwd: root })) {
    const text = await read(`${root}/${file}`, /#.*/g);
    for (const { 1: suite = '', 2: args = '', index } of text.matchAll(SUITE)) {
      const words = args.split(/[\s"]+/).filter(Boolean);
      let source: string | undefined;
      // Whatever names a file is a source; a target, a label or a flag names none.
      for (const word of words) {
        const path = `${root}/${dirname(file)}/${word}`;
        if (!statSync(path, { throwIfNoEntry: false })?.isFile()) continue;
        if (LIST.test(await read(path, /\/\/.*/g))) source ??= word;
      }
      if (words.includes('LISTED_CASES') === (source !== undefined)) continue;
      const what = source
        ? `takes its cases from a list (ValuesIn in ${source}) and does not say so: a new entry ` +
          'would be no new test in a dev tree. Add LISTED_CASES'
        : 'has LISTED_CASES and no source with ValuesIn: it is linked at every library change ' +
          'for nothing. Remove it';
      findings.push({
        file,
        line: text.slice(0, index).split('\n').length,
        message: `ulsp_add_test(${suite}) ${what}. Guard: scripts/lint/listed-cases.ts`,
      });
    }
  }
  return findings;
}

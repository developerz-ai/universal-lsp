/**
 * A test file that no CMakeLists.txt names is never compiled, and no run says so: its tests count
 * nowhere, and the suite is green without them.
 *
 * SCANNED: every *_test.c, .cc and .cpp under tests/ and graph-lite/, and the CMakeLists.txt of its
 * directory and of those above. One names it whole, or by a pattern of a loop (`mcp_${suite}_test.cpp`)
 * with the word for the variable somewhere in the same file.
 * Fix: add the file to the SOURCES of a suite, or its word to the loop's list.
 */
import { basename, dirname, join } from 'node:path';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

export const name = 'registered-tests';
export const describe = 'every test file is a source of a suite';

const literal = (text: string) => text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

/** Whether `words`, all that a CMakeLists.txt writes, name `file`. */
function names(words: Set<string>, file: string): boolean {
  if (words.has(file)) return true;
  for (const word of words) {
    const parts = word.split(/\$\{\w+\}/);
    if (parts.length !== 2) continue;
    const [before = '', behind = ''] = parts;
    const filled = new RegExp(`^${literal(before)}(\\w+)${literal(behind)}$`).exec(file)?.[1];
    if (filled !== undefined && words.has(filled)) return true;
  }
  return false;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const lists = new Map<string, Set<string>>();
  for (const file of tree.files('{tests,graph-lite}/**/CMakeLists.txt')) {
    const words = tree
      .text(file)
      .replace(/#.*/g, '')
      .split(/[\s"()]+/)
      .map((word) => (word.includes('/') ? basename(word) : word));
    lists.set(dirname(file), new Set(words));
  }
  const findings: Finding[] = [];
  for (const file of tree.files('{tests,graph-lite}/**/*_test.{c,cc,cpp}')) {
    let registered = false;
    for (let dir = dirname(file); dir !== '.' && !registered; dir = dirname(dir)) {
      const words = lists.get(dir);
      registered = words !== undefined && names(words, basename(file));
    }
    if (registered) continue;
    findings.push({
      file,
      line: 1,
      message:
        `is no source of a suite, so its tests never run: add it to the SOURCES of one in ` +
        `${join(dirname(file), 'CMakeLists.txt')}, or its word to the list of a loop there. ` +
        'Guard: scripts/lint/registered-tests.ts',
    });
  }
  return findings;
}

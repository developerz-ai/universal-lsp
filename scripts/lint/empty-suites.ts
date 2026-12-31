/**
 * A suite whose tests all stand in `#if !defined(_WIN32)` has none on Windows, and a shard that finds
 * a suite without a test there ends (scripts/suite-shard.ts): half an hour of a build, to say what the
 * text says at once.
 *
 * SCANNED: every test file that an `ulsp_add_test` builds a suite from (scripts/lib/cmake-read.ts),
 * alone or with others that have none on Windows either.
 * Fix: say it to CMake: register the suite in `if(NOT WIN32)`, or append its word to the loop's list
 * there, and take the `#if` out of the file.
 */
import { posix } from 'node:path';

import { type Command, FIRST, filesRead } from '../lib/cmake-read.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

export const name = 'empty-suites';
export const describe = 'a suite has a test on Windows, or is not built there';

const TEST_FILE = /_test\.(?:c|cc|cpp)$/;
const DIRECTIVE = /^\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)$/;
const TEST = /^\s*(?:TYPED_)?TEST(?:_F|_P)?\(/;

/** Whether `text` has tests, and none that Windows compiles. */
export function noneOnWindows(text: string): boolean {
  /** Of each `#if` that is open: whether Windows passes over what it is at, and over its `#else`. */
  const over: Array<{ here: boolean; behind: boolean }> = [];
  let any = false;
  for (const line of text.split('\n')) {
    const [, word, rest = ''] = DIRECTIVE.exec(line) ?? [];
    if (word === 'endif') over.pop();
    else if (word === 'else' || word === 'elif') {
      const behind = over.at(-1)?.behind === true;
      over.splice(-1, 1, { here: behind, behind });
    } else if (word === 'ifdef' || word === 'ifndef') {
      const windows = /^\s*_WIN32\b/.test(rest);
      over.push({ here: windows && word === 'ifndef', behind: windows && word === 'ifdef' });
    } else if (word !== undefined)
      over.push({
        here: /^\s*!\s*defined\s*\(?\s*_WIN32\b(?!.*\|\|)/.test(rest),
        behind: /^\s*defined\s*(?:\(\s*_WIN32\s*\)|_WIN32\b)(?!.*&&)/.test(rest),
      });
    else if (TEST.test(line)) {
      if (!over.some(({ here }) => here)) return false;
      any = true;
    }
  }
  return any;
}

/** The test files of each suite that one command adds: in a loop, one for each of its words. */
function suitesOf({ args }: Command): string[][] {
  const files = args.filter((words) => words.some((word) => TEST_FILE.test(word)));
  const [only] = files;
  return files.length === 1 && only ? only.map((file) => [file]) : [files.flat()];
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const there = new Set(tree.files('{tests,graph-lite}/**/*_test.{c,cc,cpp}'));
  return [...filesRead(tree)].flatMap(([list, commands]) =>
    commands
      .filter(({ name, called }) => name === 'ulsp_add_test' && !called)
      .flatMap(suitesOf)
      .map((files) =>
        files
          .map((file) => posix.join(posix.dirname(list), file))
          .filter((file) => there.has(file)),
      )
      .filter((files) => files.length > 0 && files.every((file) => noneOnWindows(tree.text(file))))
      .map(([file = '']) => ({
        file,
        line: 1,
        message:
          `has all its tests in \`#if !defined(_WIN32)\`, so its suite is empty on Windows: register ` +
          `the suite in \`if(NOT WIN32)\` in ${posix.join(posix.dirname(file), FIRST)} and take the ` +
          '`#if` out. Guard: scripts/lint/empty-suites.ts',
      })),
  );
}

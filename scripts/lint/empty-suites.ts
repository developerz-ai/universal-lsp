/**
 * A suite whose tests all stand in `#if !defined(_WIN32)` has none on Windows, and a shard that finds
 * a suite without a test there ends (scripts/suite-shard.ts): half an hour of a build, to say what the
 * text says at once.
 *
 * SCANNED: every source below tests/ and graph-lite/ that an `ulsp_add_test` builds a suite from
 * (scripts/lib/cmake-read.ts), but for a suite that is not registered on Windows. One file with a test
 * there is enough for a suite, whatever it is called.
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

const SOURCE = /\.(?:c|cc|cpp)$/;
const DIRECTIVE = /^\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)$/;
const NAMED = /^\s*_WIN32\b/;
const ON_WINDOWS = /^\s*defined\s*(?:\(\s*_WIN32\s*\)|_WIN32\b)\s*(?:$|\/[/*]|\|\|(?!.*&&))/;
const OFF_WINDOWS = /^\s*!\s*defined\s*(?:\(\s*_WIN32\s*\)|_WIN32\b)\s*(?:$|\/[/*]|&&(?!.*\|\|))/;
const TEST = /^\s*(?:TYPED_)?TEST(?:_F|_P)?\(/;

/** Whether Windows compiles a test of `text`; undefined of one that has none anywhere. */
function testOnWindows(text: string): boolean | undefined {
  /** Of each `#if` that is open: whether Windows passes over what it is at, and over its `#else`. */
  const over: Array<{ here: boolean; behind: boolean }> = [];
  let any = false;
  // A condition goes on behind a backslash at the end of its line.
  for (const line of text.replace(/\\\r?\n/g, '').split('\n')) {
    const [, word, rest = ''] = DIRECTIVE.exec(line) ?? [];
    if (word === 'endif') over.pop();
    else if (word !== undefined) {
      const asked = word === 'if' || word === 'elif';
      const isWindows = asked ? ON_WINDOWS.test(rest) : word === 'ifdef' && NAMED.test(rest);
      const isNot = asked ? OFF_WINDOWS.test(rest) : word === 'ifndef' && NAMED.test(rest);
      // Behind a branch that Windows takes it takes no other one.
      const taken = (word === 'else' || word === 'elif') && over.pop()?.behind === true;
      over.push({ here: taken || isNot, behind: taken || isWindows });
    } else if (TEST.test(line)) {
      if (!over.some(({ here }) => here)) return true;
      any = true;
    }
  }
  return any ? false : undefined;
}

/** Whether `text` has tests, and none that Windows compiles. */
export const noneOnWindows = (text: string): boolean => testOnWindows(text) === false;

const variables = (word = ''): string[] => word.match(/\$\{\w+\}/g) ?? [];

/**
 * The sources of each suite that one command adds: in a loop, one for each of its names. A source that
 * is written with the variable of the name goes with that name, `${suite}_test.cpp`, and any other one
 * with all of them. With those that a `target_sources` of `commands` puts to it.
 */
function suitesOf({ args: [names = [], ...args], written }: Command, commands: Command[]) {
  const [name, ...words] = written;
  const loop = variables(name);
  const goesAlong = (at: number, files: string[]) =>
    files.length === names.length && variables(words[at]).some((each) => loop.includes(each));
  return names.map((suite, i) => [
    ...args.flatMap((files, at) => (goesAlong(at, files) ? files.slice(i, i + 1) : files)),
    ...commands
      .filter(({ name, called, offWindows }) => name === 'target_sources' && !called && !offWindows)
      .filter(({ args: [target] }) => target?.includes(suite))
      .flatMap((more) => more.args.slice(1).flat()),
  ]);
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const there = new Set(tree.files('{tests,graph-lite}/**/*.{c,cc,cpp}'));
  return [...filesRead(tree)].flatMap(([list, commands]) =>
    commands
      .filter(({ name, called, offWindows }) => name === 'ulsp_add_test' && !called && !offWindows)
      .flatMap((suite) => suitesOf(suite, commands))
      .map((files) =>
        files
          .filter((file) => SOURCE.test(file))
          .map((file) => posix.join(posix.dirname(list), file))
          .filter((file) => there.has(file) && testOnWindows(tree.text(file)) !== undefined),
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

/**
 * A test file that no CMakeLists.txt builds is never compiled, and no run says so: its tests count
 * nowhere, and the suite is green without them.
 *
 * SCANNED: every *_test.c, .cc and .cpp under tests/ and graph-lite/, and what the commands of each
 * CMakeLists.txt that an add_subdirectory leads to, from the first one on, build a target from
 * (scripts/lib/cmake-read.ts, LISTS in cmake-rules.ts). A path is of the directory of the file that
 * writes it, and `mcp_${suite}_test.cpp` is one path for each value of the loop that it stands in, or
 * of a `set` above it. What it cannot follow, a generator expression or a variable of another file,
 * names nothing; nor does the body of a function, which only a call of it runs.
 * Fix: add the file to the SOURCES of a suite, or its word to the loop's list.
 */
import { posix } from 'node:path';
import { type Command, commandsOf, FIRST, filesRead } from '../lib/cmake-read.ts';
import { LISTS } from '../lib/cmake-rules.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

export const name = 'registered-tests';
export const describe = 'every test file is a source of a suite';

/** The files that the commands of the CMakeLists.txt in `dir` build something from. */
const builtFrom = (commands: readonly Command[], dir: string): string[] =>
  commands
    .filter(({ name, called }) => LISTS.includes(name) && !called)
    .flatMap(({ args }) => args.flat().map((word) => posix.join(dir, word)));

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const read = filesRead(tree);
  if (!read.has(FIRST))
    return [
      { file: FIRST, line: 1, message: 'is not there, so nothing says which tests are built' },
    ];
  const built = new Set([...read].flatMap(([file, all]) => builtFrom(all, posix.dirname(file))));
  /** Of the ones that CMake never opens, the file that would build each test. */
  const unread = new Map(
    tree
      .files('{tests,graph-lite}/**/CMakeLists.txt')
      .filter((file) => !read.has(file))
      .flatMap((file) =>
        builtFrom(commandsOf(tree.text(file)), posix.dirname(file)).map((test) => [test, file]),
      ),
  );
  return tree
    .files('{tests,graph-lite}/**/*_test.{c,cc,cpp}')
    .filter((file) => !built.has(file))
    .map((file) => {
      const by = unread.get(file);
      return {
        file,
        line: 1,
        message: `${
          by === undefined
            ? 'is no source of a suite, so its tests never run: add it to the SOURCES of one in ' +
              `${posix.join(posix.dirname(file), FIRST)}, or its word to the list of a loop there.`
            : `is a source of a suite in ${by}, which no add_subdirectory leads to, so its tests ` +
              'never run: add one to the CMakeLists.txt above it.'
        } Guard: scripts/lint/registered-tests.ts`,
      };
    });
}

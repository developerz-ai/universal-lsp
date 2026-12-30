/**
 * A test file that no CMakeLists.txt builds is never compiled, and no run says so: its tests count
 * nowhere, and the suite is green without them.
 *
 * SCANNED: every *_test.c, .cc and .cpp under tests/ and graph-lite/, and what the commands of the
 * CMakeLists.txt there build a target from (scripts/lib/cmake-rules.ts). A path is of the directory
 * of the file that writes it, and `mcp_${suite}_test.cpp` is one path for each value of the loop that
 * it stands in, or of a `set` above it. What it cannot follow, a generator expression or a variable
 * of another file, names nothing; nor does the body of a function, which only a call of it runs.
 * Fix: add the file to the SOURCES of a suite, or its word to the loop's list.
 */
import { posix } from 'node:path';
import { callsOf, LISTS } from '../lib/cmake-rules.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

export const name = 'registered-tests';
export const describe = 'every test file is a source of a suite';

/** What the variables of a CMakeLists.txt hold where it is read to. */
type Values = Map<string, string[] | undefined>;

/** `word` once for each value of a variable in it; one that is not known stays as it is written. */
function filled(word: string, values: Values): string[] {
  const variable = /\$\{(\w+)\}/.exec(word);
  if (variable === null) return [word];
  const [written, name = ''] = variable;
  const before = word.slice(0, variable.index);
  const behind = filled(word.slice(variable.index + written.length), values);
  return (values.get(name) ?? [written]).flatMap((value) =>
    behind.map((rest) => before + value + rest),
  );
}

/** What `foreach(x a b)` and `foreach(x IN LISTS all ITEMS c)` go through, after the `x`. */
function itemsOf(words: string[], values: Values): string[] {
  if (words[0] !== 'IN') return words;
  let lists = false;
  return words.slice(1).flatMap((word) => {
    if (word === 'LISTS' || word === 'ITEMS') {
      lists = word === 'LISTS';
      return [];
    }
    return lists ? (values.get(word) ?? []) : [word];
  });
}

/** The files that `text`, the CMakeLists.txt of `dir`, builds something from. */
function builtFrom(text: string, dir: string): string[] {
  const values: Values = new Map([['CMAKE_CURRENT_SOURCE_DIR', ['.']]]);
  const loops: Array<{ variable: string; outside: string[] | undefined }> = [];
  const built: string[] = [];
  let defining = 0;
  for (const { name, args } of callsOf(text)) {
    if (/^(?:function|macro)$/i.test(name)) defining++;
    else if (/^end(?:function|macro)$/i.test(name)) defining--;
    if (defining > 0) continue;
    const words = args
      .filter((word) => word !== '(' && word !== ')')
      .flatMap((word) => word.replace(/^"|"$/g, '').split(';'))
      .flatMap((word) => filled(word, values));
    const [first = '', ...rest] = words;
    if (name === 'set') values.set(first, rest);
    else if (name === 'list' && first === 'APPEND') {
      const [list = '', ...more] = rest;
      values.set(list, [...(values.get(list) ?? []), ...more]);
    } else if (name === 'foreach') {
      loops.push({ variable: first, outside: values.get(first) });
      values.set(first, itemsOf(rest, values));
    } else if (name === 'endforeach') {
      const loop = loops.pop();
      if (loop) values.set(loop.variable, loop.outside);
    } else if (LISTS.includes(name)) built.push(...words.map((word) => posix.join(dir, word)));
  }
  return built;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const built = new Set(
    tree
      .files('{tests,graph-lite}/**/CMakeLists.txt')
      .flatMap((file) => builtFrom(tree.text(file), posix.dirname(file))),
  );
  return tree
    .files('{tests,graph-lite}/**/*_test.{c,cc,cpp}')
    .filter((file) => !built.has(file))
    .map((file) => ({
      file,
      line: 1,
      message:
        `is no source of a suite, so its tests never run: add it to the SOURCES of one in ` +
        `${posix.join(posix.dirname(file), 'CMakeLists.txt')}, or its word to the list of a loop ` +
        'there. Guard: scripts/lint/registered-tests.ts',
    }));
}

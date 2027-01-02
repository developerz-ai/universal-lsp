/**
 * What the CMakeLists.txt of a checkout do when CMake reads them, as far as their text says it: each
 * command with the values of a loop, or of a `set` above it, in the place of a variable, and the
 * directories that an `add_subdirectory` leads to from the first one. A file that none leads to is
 * one CMake never opens.
 *
 * Every branch of an `if` is taken for one that runs, and a command in one that Windows passes over
 * says so (`offWindows`). What only a configure knows, a generator
 * expression, a variable of another file, or an argument of a function, stays as it is written. The
 * body of a loop over nothing does not run: that is a list which is empty here for certain.
 */
import { posix } from 'node:path';

import { callsOf } from './cmake-rules.ts';
import type { SourceTree } from './source-tree.ts';

/** The file that CMake reads first. */
export const FIRST = 'CMakeLists.txt';

export interface Command {
  /** In small letters, however the file has it. */
  name: string;
  /** Its arguments, quotes and parentheses taken off: in a loop, each with all it is in turn. */
  args: string[][];
  /** The same as the file has them, `${suite}_test.cpp`: which of them go with a loop. */
  written: string[];
  /** In the body of a function or a macro: only a call of it runs this, and with other values. */
  called: boolean;
  /** In a branch of an `if`, here or around the `add_subdirectory` of this file, not run on Windows. */
  offWindows: boolean;
}

/** Of what a condition asks about the system: whether it holds on Windows. */
const ON_WINDOWS = new Map([
  ['WIN32', true],
  ['UNIX', false],
  ['APPLE', false],
  ['LINUX', false],
]);

/** Whether the condition of an `if` holds on Windows; undefined where it asks for more than that. */
function holdsOnWindows(condition: readonly string[]): boolean | undefined {
  if (condition.some((word) => /^(?:OR|[()])$/.test(word))) return undefined;
  const parts = condition.join(' ').split(' AND ');
  const said = parts.map((part) => {
    const [, not, name = '', system] = /^(NOT )?(\w+)(?: STREQUAL "?(\w+)"?)?$/.exec(part) ?? [];
    const holds =
      system === undefined
        ? ON_WINDOWS.get(name)
        : name === 'CMAKE_SYSTEM_NAME'
          ? system === 'Windows'
          : undefined;
    return holds === undefined ? undefined : holds !== (not !== undefined);
  });
  if (said.includes(false)) return false;
  return said.includes(undefined) ? undefined : true;
}

/** What the variables of a CMakeLists.txt hold where it is read to. */
type Values = Map<string, string[] | undefined>;

/** `set(x)` and `set(x "")`: a list of nothing. One that is not known is no such list. */
const isEmpty = (list: readonly string[] | undefined) => list?.join('') === '';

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

/**
 * What `foreach(x a b)` and `foreach(x IN LISTS all ITEMS c)` go through, after the `x`. A list that is
 * not known is one item, `${x}` as the body writes it, so it is never taken for an empty one.
 */
function itemsOf([variable = '', ...words]: string[], values: Values): string[] {
  if (words[0] !== 'IN') return words;
  let lists = false;
  return words.slice(1).flatMap((word) => {
    if (word === 'LISTS' || word === 'ITEMS') {
      lists = word === 'LISTS';
      return [];
    }
    if (!lists) return [word];
    const all = values.get(word) ?? [`\${${variable}}`];
    return isEmpty(all) ? [] : all;
  });
}

/** The commands of one CMakeLists.txt, in order. `offWindows`: of one that Windows does not come to. */
export function commandsOf(text: string, offWindows = false): Command[] {
  const values: Values = new Map([['CMAKE_CURRENT_SOURCE_DIR', ['.']]]);
  const loops: Array<{ variable: string; outside: string[] | undefined }> = [];
  const commands: Command[] = [];
  let called = 0;
  /** Of each `if` that is open: whether Windows passes over this branch, and has had its own. */
  const branches: Array<{ off: boolean; had: boolean }> = [];
  /** Loops that are open, from one over nothing on. */
  let skipped = 0;
  for (const { name, args } of callsOf(text)) {
    if (skipped > 0) {
      if (name === 'foreach') skipped++;
      else if (name === 'endforeach') skipped--;
      continue;
    }
    if (/^(?:if|elseif|else)$/.test(name)) {
      const had = name === 'if' ? false : (branches.pop()?.had ?? false);
      const holds = name === 'else' ? true : holdsOnWindows(args.slice(1, -1));
      branches.push({ off: had || holds === false, had: had || holds === true });
    } else if (name === 'endif') branches.pop();
    const off = offWindows || branches.some((branch) => branch.off);
    if (/^(?:function|macro)$/.test(name)) called++;
    else if (/^end(?:function|macro)$/.test(name)) called--;
    const written = args
      .filter((word) => word !== '(' && word !== ')')
      .flatMap((word) => word.replace(/^"|"$/g, '').split(';'));
    if (called > 0) {
      const args = written.map((word) => [word]);
      commands.push({ name, args, written, called: true, offWindows: off });
      continue;
    }
    const each = written.map((word) => filled(word, values));
    commands.push({ name, args: each, written, called: false, offWindows: off });
    const words = each.flat();
    const [first = '', ...rest] = words;
    // Empty in one branch, and maybe not in the other.
    if (name === 'set' && isEmpty(rest) && branches.length > 0)
      values.set(first, isEmpty(values.get(first)) ? undefined : values.get(first));
    // Of two branches one runs, and which one is not known: it holds what either gives it.
    else if (name === 'set')
      values.set(
        first,
        branches.length > 0 ? [...new Set([...(values.get(first) ?? []), ...rest])] : rest,
      );
    else if (name === 'list' && first === 'APPEND') {
      const [list = '', ...more] = rest;
      values.set(list, [...(values.get(list) ?? []), ...more]);
    } else if (name === 'foreach') {
      const items = itemsOf(words, values);
      if (items.length === 0) {
        skipped = 1;
        continue;
      }
      loops.push({ variable: first, outside: values.get(first) });
      values.set(first, items);
    } else if (name === 'endforeach') {
      const loop = loops.pop();
      if (loop) values.set(loop.variable, loop.outside);
    } else {
      // `file(GLOB parts ..)`, or a function of ours: whoever is given the name may fill the list.
      for (const word of words) if (isEmpty(values.get(word))) values.set(word, undefined);
    }
  }
  return commands;
}

/** Each CMakeLists.txt that CMake opens, with its commands; none where the first one is missing. */
export function filesRead(tree: SourceTree): Map<string, Command[]> {
  const there = new Set(tree.files('**/CMakeLists.txt'));
  const read = new Map<string, Command[]>();
  /** Of each file that was read: whether Windows comes to it by none of the ways followed so far. */
  const reached = new Map<string, boolean>();
  const open = [{ file: FIRST, off: false }];
  for (let next = open.pop(); next !== undefined; next = open.pop()) {
    const { file, off } = next;
    // Read again, and all that it adds, where the first way was one that Windows does not go.
    if (!there.has(file) || reached.get(file) === false || reached.get(file) === off) continue;
    const commands = commandsOf(tree.text(file), off);
    reached.set(file, off);
    read.set(file, commands);
    for (const { name, args, called, offWindows } of commands)
      if (name === 'add_subdirectory' && !called)
        for (const dir of args[0] ?? [])
          open.push({ file: posix.join(posix.dirname(file), dir, FIRST), off: offWindows });
  }
  return read;
}

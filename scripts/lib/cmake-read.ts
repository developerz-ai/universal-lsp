/**
 * What the CMakeLists.txt of a checkout do when CMake reads them, as far as their text says it: each
 * command with the values of a loop, or of a `set` above it, in the place of a variable, and the
 * directories that an `add_subdirectory` leads to from the first one. A file that none leads to is
 * one CMake never opens.
 *
 * Every branch of an `if` is taken for one that runs. What only a configure knows, a generator
 * expression, a variable of another file, or an argument of a function, stays as it is written.
 */
import { posix } from 'node:path';

import { callsOf } from './cmake-rules.ts';
import type { SourceTree } from './source-tree.ts';

/** The file that CMake reads first. */
export const FIRST = 'CMakeLists.txt';

export interface Command {
  name: string;
  /** Its arguments, quotes and parentheses taken off: in a loop, each with all it is in turn. */
  args: string[][];
  /** In the body of a function or a macro: only a call of it runs this, and with other values. */
  called: boolean;
}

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

/** The commands of one CMakeLists.txt, in order. */
export function commandsOf(text: string): Command[] {
  const values: Values = new Map([['CMAKE_CURRENT_SOURCE_DIR', ['.']]]);
  const loops: Array<{ variable: string; outside: string[] | undefined }> = [];
  const commands: Command[] = [];
  let called = 0;
  for (const { name, args } of callsOf(text)) {
    if (/^(?:function|macro)$/i.test(name)) called++;
    else if (/^end(?:function|macro)$/i.test(name)) called--;
    const written = args
      .filter((word) => word !== '(' && word !== ')')
      .flatMap((word) => word.replace(/^"|"$/g, '').split(';'));
    if (called > 0) {
      commands.push({ name, args: written.map((word) => [word]), called: true });
      continue;
    }
    const each = written.map((word) => filled(word, values));
    commands.push({ name, args: each, called: false });
    const [first = '', ...rest] = each.flat();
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
    }
  }
  return commands;
}

/** Each CMakeLists.txt that CMake opens, with its commands; none where the first one is missing. */
export function filesRead(tree: SourceTree): Map<string, Command[]> {
  const there = new Set(tree.files('**/CMakeLists.txt'));
  const read = new Map<string, Command[]>();
  const open = [FIRST];
  for (let file = open.pop(); file !== undefined; file = open.pop()) {
    if (read.has(file) || !there.has(file)) continue;
    const commands = commandsOf(tree.text(file));
    read.set(file, commands);
    for (const { name, args, called } of commands)
      if (name === 'add_subdirectory' && !called)
        for (const dir of args[0] ?? []) open.push(posix.join(posix.dirname(file), dir, FIRST));
  }
  return read;
}

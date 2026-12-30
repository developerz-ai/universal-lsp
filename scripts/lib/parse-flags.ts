/** How `bin/dev parse` asks a compiler about a file, and what the compiler says it read. */
import { resolve } from 'node:path';

const MACRO = /^-D(\w+)/;

/**
 * `flags`, with every include directory and macro of `others` that it lacks. A source no build
 * knows yet has no flags, and files of one directory can be of several targets: with those of one
 * neighbour 221 of our 1,468 sources lacked something they include or name, with those of all 40.
 */
export function withPathsOf(flags: readonly string[], others: readonly string[][]): string[] {
  const out = [...flags];
  const macros = new Set(flags.flatMap((flag) => MACRO.exec(flag)?.[1] ?? []));
  for (const other of others) {
    for (const [i, word] of other.entries()) {
      const macro = MACRO.exec(word)?.[1];
      if (macro !== undefined ? macros.has(macro) : out.includes(word)) continue;
      if (macro !== undefined) macros.add(macro);
      if (macro !== undefined || word.startsWith('-I')) out.push(word);
      else if (other[i - 1] === '-isystem') out.push('-isystem', word);
    }
  }
  return out;
}

/** The files a make rule (`-MMD`) names behind its target, make's escapes undone. */
export const filesRead = (rule: string, directory: string): string[] =>
  rule
    .replace(/\\\r?\n/g, ' ')
    .replace(/^.*?:(?:\s|$)/s, '')
    .split(/(?<!\\)\s+/)
    .filter(Boolean)
    .map((word) => resolve(directory, word.replace(/\\([ #])/g, '$1').replaceAll('$$', '$')));

import { isAbsolute, relative } from 'node:path';

/**
 * One entry of a compile_commands.json, and the argv it stands for. CMake writes `command`
 * as a POSIX shell line on Unix, quoting a path with a space in it, and on Windows as the
 * programs there split their own; read it as those do, never by matching text in it.
 */
export interface CompileCommand {
  /** The build tree. */
  directory: string;
  file: string;
  output?: string;
  command?: string;
  arguments?: string[];
}

/**
 * A `command` string split as a POSIX shell would (CMake quotes it that way on
 * Unix): '…' literal, "…" with `\` escapes, a bare `\` escaping one character.
 */
export function shellWords(command: string): string[] {
  const words: string[] = [];
  // Separators are blanks and newlines only, never other Unicode whitespace.
  const WORD_PART = /'([^']*)'|"((?:[^"\\]|\\[\s\S])*)"|\\([\s\S])|([^ \t\n'"\\]+)|([ \t\n]+)/g;
  let word: string | null = null;
  for (const [, single, double, escaped, bare, space] of command.matchAll(WORD_PART)) {
    if (space !== undefined) {
      if (word !== null) words.push(word);
      word = null;
      continue;
    }
    if (escaped === '\n') continue; // a line continuation: joins, starts no word
    // In "…" a backslash escapes only $ ` " \ and newline (a newline: removed).
    const quoted = double?.replace(/\\([$`"\\\n])/g, (_, c: string) => (c === '\n' ? '' : c));
    const part = single ?? quoted ?? escaped ?? bare;
    word = (word ?? '') + part;
  }
  if (word !== null) words.push(word);
  return words;
}

/**
 * A `command` as a program on Windows splits it (CommandLineToArgvW): only `"` quotes, and a
 * backslash is itself, unless a `"` follows: `\\"` is a backslash and a quote, `\"` a plain `"`.
 * So is `""` in quotes.
 */
export function windowsWords(command: string): string[] {
  const words: string[] = [];
  let word: string | null = null;
  let quoted = false;
  let paired = false; // the second of `""` in quotes
  for (const { 0: part, 1: slashes = '', 2: quote, index } of command.matchAll(
    /(\\*)(")|\\+|[^\\"]/g,
  )) {
    if (paired) paired = false;
    else if (quote !== undefined) {
      word = (word ?? '') + '\\'.repeat(slashes.length >> 1);
      paired = slashes.length % 2 === 0 && quoted && command[index + part.length] === '"';
      if (slashes.length % 2 === 1 || paired) word += '"';
      else quoted = !quoted;
    } else if (!quoted && /[ \t\n]/.test(part)) {
      if (word !== null) words.push(word);
      word = null;
    } else word = (word ?? '') + part;
  }
  if (word !== null) words.push(word);
  return words;
}

const words = process.platform === 'win32' ? windowsWords : shellWords;

/** The argv of an entry: its `arguments`, else its `command`, split as it is on this system. */
export const argvOf = (c: CompileCommand): string[] => c.arguments ?? words(c.command ?? '');

/**
 * The object an entry makes, as ninja names it: relative to the build tree. CMake writes `output`
 * so too, or (CMake 4) as a whole path, or (before 3.20) not at all; the command names it then.
 */
export function objectOf(c: CompileCommand): string | undefined {
  const argv = c.output === undefined ? argvOf(c) : [];
  const at = argv.indexOf('-o');
  const object = c.output ?? (at === -1 ? undefined : argv[at + 1]);
  return object !== undefined && isAbsolute(object) ? relative(c.directory, object) : object;
}

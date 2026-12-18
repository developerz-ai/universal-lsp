/**
 * One entry of a compile_commands.json, and the argv it stands for. CMake writes `command`
 * as a POSIX shell line on Unix, quoting a path with a space in it; read it as the shell
 * does, never by matching text in it.
 */
export interface CompileCommand {
  directory: string;
  file: string;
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

/** The argv of an entry: its `arguments`, else its `command` split as the shell would. */
export const argvOf = (c: CompileCommand): string[] => c.arguments ?? shellWords(c.command ?? '');

/**
 * Grammar scanners keep the full UBSan set, and the asan build proves it — read
 * from what the compiler actually receives (the asan build's
 * compile_commands.json), not from CMake source text.
 *
 * WHY: upstream scanners define `void *tree_sitter_<lang>_external_scanner_create()`
 * (empty, unprototyped) and tree-sitter calls it through `void *(*)(void)` —
 * C17-compatible, yet clang's -fsanitize=function aborts the first parse (#121,
 * #123). cmake/Grammars.cmake fixes the type, not the check: each scanner.c is
 * compiled with `-include …/scanner_prototypes/<id>.h`, which declares
 * `<symbol>_external_scanner_create(void)`, so a mismatched definition is a
 * compile error. Three accidental diffs would undo that:
 *
 * - a scanner TU losing its forced prototype, or its sanitizers;
 * - `-fno-sanitize=` naming `function` or a group holding it (`undefined`, `all`)
 *   on any TU — switching the check off instead of fixing the type;
 * - the asan build leaving clang: GCC has no function sanitizer, so the suite's
 *   parse through every scanner stops being the regression test for this.
 */

export interface CompileCommand {
  directory: string;
  file: string;
  command?: string;
  arguments?: string[];
}

const SUPPRESSES_FUNCTION = /^-fno-sanitize=(?:.*,)?(?:function|undefined|all)(?:,|$)/;
const KEEPS_FUNCTION = /^-fsanitize=(?:.*,)?(?:function|undefined|all)(?:,|$)/;
const SCANNER_TARGET = /(?:^|\/)ts_grammar_(.+?)_scanner\.dir\//;
const FIX =
  "Fix the callee's type instead (cmake/Grammars.cmake force-includes a prototyped " +
  '`<symbol>_external_scanner_create(void)`). Check: scripts/sanitizer-commands.ts';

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

const argvOf = (c: CompileCommand) => c.arguments ?? shellWords(c.command ?? '');

/** Every `-include` operand, joined (`-include<path>`) or split (`-include <path>`). */
function forcedIncludes(argv: string[]): string[] {
  const out: string[] = [];
  argv.forEach((arg, i) => {
    if (arg === '-include' && argv[i + 1]) out.push(argv[i + 1] as string);
    else if (arg.startsWith('-include') && arg.length > '-include'.length) out.push(arg.slice(8));
  });
  return out;
}

const outputOf = (argv: string[]) => argv[argv.indexOf('-o') + 1] ?? '';

/** Problems with an asan compile database, one sentence each; empty when sound. */
export function auditCompileCommands(commands: CompileCommand[]): string[] {
  const problems: string[] = [];
  let scanners = 0;
  for (const c of commands) {
    const argv = argvOf(c);
    const compiler = (argv[0] ?? '').split('/').pop() ?? '';
    if (!compiler.includes('clang')) {
      problems.push(
        `${c.file}: compiled by \`${argv[0]}\`, not clang — GCC has no -fsanitize=function, so ` +
          'the asan suite stops catching a scanner called through the wrong type (#121). Pin ' +
          'CMAKE_C_COMPILER "clang" and CMAKE_CXX_COMPILER "clang++" in the asan preset.',
      );
    }
    for (const arg of argv.filter((a) => SUPPRESSES_FUNCTION.test(a))) {
      problems.push(`${c.file}: \`${arg}\` switches off UBSan's function-type check. ${FIX}`);
    }
    if (!/(?:^|\/)scanner\.(?:c|cc|cpp)$/.test(c.file)) continue;
    scanners += 1;
    const id = SCANNER_TARGET.exec(outputOf(argv))?.[1];
    if (!id) {
      problems.push(
        `${c.file}: a grammar scanner built outside a ts_grammar_<id>_scanner target, so ` +
          'nothing force-includes its create() prototype. Build it through cmake/Grammars.cmake.',
      );
      continue;
    }
    if (!forcedIncludes(argv).some((p) => p.endsWith(`/scanner_prototypes/${id}.h`))) {
      problems.push(
        `${c.file}: scanner "${id}" lost \`-include …/scanner_prototypes/${id}.h\`; clang ` +
          'UBSan then aborts on its unprototyped create(). ' +
          FIX,
      );
    }
    if (!argv.some((a) => KEEPS_FUNCTION.test(a))) {
      problems.push(
        `${c.file}: scanner "${id}" is built without -fsanitize=undefined (or function), so ` +
          'the asan suite no longer checks it. Link it to ulsp_sanitizers (cmake/Grammars.cmake).',
      );
    }
  }
  if (scanners === 0) {
    problems.push(
      'no grammar scanner in the compile database: this check would match nothing. Is it the ' +
        'asan build of the whole repo (cmake --preset asan)?',
    );
  }
  return problems;
}

/**
 * `-fno-sanitize=function` lives in exactly one place: the grammar scanner.c
 * source property in cmake/Grammars.cmake. It must be there, and nowhere else.
 *
 * WHY THIS IS MECHANICAL: upstream scanners define
 * `void *tree_sitter_<lang>_external_scanner_create()` (empty, unprototyped) and
 * tree-sitter calls it through `void *(*)(void)` — compatible under C17
 * 6.7.6.3p15, yet clang's UBSan reports it on the first parse (nightly
 * fuzz_types). Dropping the flag, or moving it to `target_compile_options` where
 * it lands BEFORE ulsp_sanitizers' `-fsanitize=…` and is silently overridden,
 * brings that false positive back. Spreading it to our own targets, a preset or a
 * workflow switches off a real check over code we wrote. Neither diff looks wrong.
 *
 * Scanned, `#` comments stripped: every CMake file and CMakePresets.json outside
 * build trees, and .github/workflows/*.yml.
 */
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

export const name = 'grammar-sanitize-function';
export const describe =
  '-fno-sanitize=function only on the grammar scanner.c source property (Grammars.cmake)';

const CMAKE = 'cmake/Grammars.cmake';
const SCAN = [
  'CMakeLists.txt',
  'CMakePresets.json',
  '{cmake,graph-lite,engine,analysis,daemon,cli,tests}/**/{CMakeLists.txt,*.cmake}',
  '.github/workflows/*.yml',
];
const FLAG = /-fno-sanitize=[\w,-]*\bfunction\b/g;
/** The one permitted home: a source option, so it follows ulsp_sanitizers' flags. */
const HOME = /set_source_files_properties\(\s*"\$\{src_dir\}\/scanner\.c"[^)]*\)/;

const GUARD = 'Guard: scripts/lint/grammar-sanitize-function.ts';

/** `#` comments blanked to spaces, so offsets and line numbers still match the file. */
function stripHashComments(text: string): string {
  return text.replace(/#.*$/gm, (comment) => ' '.repeat(comment.length));
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  let home = false;
  for (const pattern of SCAN) {
    for await (const rel of new Glob(pattern).scan({ cwd: root, dot: true })) {
      const text = await Bun.file(`${root}/${rel}`).text();
      const code = rel.endsWith('.json') ? text : stripHashComments(text);
      const span = rel === CMAKE ? HOME.exec(code) : null;
      for (const match of code.matchAll(FLAG)) {
        const at = match.index ?? 0;
        if (span && at >= span.index && at < span.index + span[0].length) {
          home = true;
          continue;
        }
        findings.push({
          file: rel,
          line: code.slice(0, at).split('\n').length,
          message:
            `\`${match[0]}\` here switches off UBSan's function-type check outside the grammar ` +
            'scanners. Only the scanner.c source property in cmake/Grammars.cmake may carry it ' +
            '(C17-compatible K&R `external_scanner_create()` definitions). Fix the call type ' +
            `in our code instead. ${GUARD}`,
        });
      }
    }
  }
  if (!home) {
    findings.push({
      file: CMAKE,
      line: 1,
      message:
        'grammar scanners lack -fno-sanitize=function: clang UBSan then reports the C17-' +
        'compatible `tree_sitter_<lang>_external_scanner_create()` call on the first parse. ' +
        `Restore \`set_source_files_properties("\${src_dir}/scanner.c" PROPERTIES COMPILE_OPTIONS ` +
        '"$<$<C_COMPILER_ID:Clang,AppleClang>:-fno-sanitize=function>")` — a source option, ' +
        `since a target option precedes ulsp_sanitizers' -fsanitize=… and is overridden. ${GUARD}`,
    });
  }
  return findings;
}

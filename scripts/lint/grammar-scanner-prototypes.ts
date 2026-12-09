/**
 * Grammar scanners keep the full UBSan set, and the clang suite proves it.
 *
 * WHY THIS IS MECHANICAL: upstream scanners define
 * `void *tree_sitter_<lang>_external_scanner_create()` (empty, unprototyped) and
 * tree-sitter calls it through `void *(*)(void)` — C17-compatible, yet clang's
 * -fsanitize=function aborts the first parse (nightly fuzz_extract / fuzz_types,
 * #121, #123). cmake/Grammars.cmake fixes the type, not the check: each scanner.c
 * force-includes a generated `<symbol>_external_scanner_create(void)` prototype.
 * Three diffs that look harmless undo that, and only a nightly fuzz run would say so:
 *
 * - dropping the forced include (the abort returns);
 * - `-fno-sanitize=…function…` anywhere — the cheap "fix" that switches the check
 *   off instead (scanned: every CMake file, CMakePresets.json, the workflows);
 * - the `asan` preset leaving clang: GCC has no function sanitizer, so the suite's
 *   parse through every scanner (analysis_grammar_registry_test) stops being the
 *   regression test for this.
 *
 * `#` comments are stripped from CMake and YAML before matching.
 */
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

export const name = 'grammar-scanner-prototypes';
export const describe =
  'scanners force-include their create() prototype; no -fno-sanitize=function; asan is clang';

const CMAKE = 'cmake/Grammars.cmake';
const PRESETS = 'CMakePresets.json';
const SCAN = [
  'CMakeLists.txt',
  PRESETS,
  '{cmake,graph-lite,engine,analysis,daemon,cli,tests}/**/{CMakeLists.txt,*.cmake}',
  '.github/workflows/*.yml',
];
const NO_FUNCTION = /-fno-sanitize=[\w,-]*\bfunction\b/g;
const PROTOTYPE = /_external_scanner_create\(void\);/;
const FORCED = /target_compile_options\(\s*ts_grammar_\$\{id\}_scanner\b[^)]*-include\$\{_proto\}/;

const GUARD = 'Guard: scripts/lint/grammar-scanner-prototypes.ts';

/** `#` comments blanked to spaces, so offsets and line numbers still match the file. */
function stripHashComments(text: string): string {
  return text.replace(/#.*$/gm, (comment) => ' '.repeat(comment.length));
}

const lineOf = (text: string, at: number) => text.slice(0, at).split('\n').length;

async function suppressions(root: string): Promise<Finding[]> {
  const findings: Finding[] = [];
  for (const pattern of SCAN) {
    for await (const rel of new Glob(pattern).scan({ cwd: root, dot: true })) {
      const text = await Bun.file(`${root}/${rel}`).text();
      const code = rel.endsWith('.json') ? text : stripHashComments(text);
      for (const match of code.matchAll(NO_FUNCTION)) {
        findings.push({
          file: rel,
          line: lineOf(code, match.index ?? 0),
          message:
            `\`${match[0]}\` switches off UBSan's function-type check. Fix the callee's type ` +
            `instead — for grammar scanners ${CMAKE} force-includes a prototyped ` +
            `\`<symbol>_external_scanner_create(void)\`. ${GUARD}`,
        });
      }
    }
  }
  return findings;
}

async function forcedPrototype(root: string): Promise<Finding[]> {
  const file = Bun.file(`${root}/${CMAKE}`);
  const code = (await file.exists()) ? stripHashComments(await file.text()) : '';
  if (PROTOTYPE.test(code) && FORCED.test(code)) return [];
  return [
    {
      file: CMAKE,
      line: 1,
      message:
        'grammar scanners lost their forced create() prototype: clang UBSan then aborts on the ' +
        'C17-compatible `tree_sitter_<lang>_external_scanner_create()` call. Restore the generated ' +
        'header declaring `<symbol>_external_scanner_create(void);` and the ' +
        `\`target_compile_options(ts_grammar_\${id}_scanner … -include\${_proto})\` that includes ` +
        `it. ${GUARD}`,
    },
  ];
}

interface Preset {
  name?: string;
  cacheVariables?: Record<string, unknown>;
}

async function asanIsClang(root: string): Promise<Finding[]> {
  const file = Bun.file(`${root}/${PRESETS}`);
  const presets = (await file.exists())
    ? (((await file.json()) as { configurePresets?: Preset[] }).configurePresets ?? [])
    : [];
  const vars = presets.find((p) => p.name === 'asan')?.cacheVariables ?? {};
  if (vars.CMAKE_C_COMPILER === 'clang' && vars.CMAKE_CXX_COMPILER === 'clang++') return [];
  return [
    {
      file: PRESETS,
      line: 1,
      message:
        'the `asan` preset must pin CMAKE_C_COMPILER "clang" and CMAKE_CXX_COMPILER "clang++": ' +
        'GCC has no -fsanitize=function, so under it the suite no longer catches a scanner ' +
        `called through an incompatible function type (#121). ${GUARD}`,
    },
  ];
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  return [
    ...(await suppressions(root)),
    ...(await forcedPrototype(root)),
    ...(await asanIsClang(root)),
  ];
}

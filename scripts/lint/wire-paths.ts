/**
 * On Windows `std::filesystem::path` reads a narrow string in the system's code page. What
 * the wire and the index hold is UTF-8, so `path(project_path)` names another file for
 * `C:\Users\José`, and a write tool would create it. `core::path_from_utf8`
 * (engine/core/path_encoding.hpp) reads UTF-8 on every system.
 *
 * SCANNED: the layers whose strings come from a client or the index: engine/src/mcp, lsp,
 * session, render, index and rpc, comments stripped. Two spellings are refused:
 *   - a path made of anything but a literal or a path (`fs::path(relative)`,
 *     `fs::path named(project_path)`);
 *   - a path joined with a record's string (`root / rec.path`).
 *
 * Fix: `core::path_from_utf8(...)`; a copy of a path is written with `=`.
 */
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = 'engine/src/{mcp,lsp,session,render,index,rpc}/**/*.{cpp,hpp}';
// Not a declaration (`fs::path root_of(const X& x)`), a move, nor a literal, wide or not.
const MADE =
  /\b(?:std::filesystem|filesystem|fs)::path(?:\s+\w+)?\s*[({]\s*(?!["')}]|L"|u8"|const\b|std::|fs::)[^;]*/g;
const JOINED = /\/\s*(?:\w+(?:\(\))?(?:\.|->))+path\b(?!\s*\()/g;

export const name = 'wire-paths';
export const describe =
  'a path made of UTF-8 from the wire or the index goes through path_from_utf8';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    const text = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
    for (const match of [...text.matchAll(MADE), ...text.matchAll(JOINED)]) {
      findings.push({
        file: rel,
        line: text.slice(0, match.index).split('\n').length,
        message:
          `\`${match[0].split('\n')[0]?.trim()}\` reads UTF-8 in the code page on Windows: use ` +
          'core::path_from_utf8 (engine/core/path_encoding.hpp). Guard: scripts/lint/wire-paths.ts',
      });
    }
  }
  return findings;
}

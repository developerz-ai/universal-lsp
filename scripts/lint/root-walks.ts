/**
 * `ts_node_parent(node)` descends from the root and scans the children of every
 * level on the way; `ts_node_prev_sibling`, `ts_node_next_sibling` and their
 * `_named_` forms find the parent like that first. One call per definition,
 * import or macro is therefore quadratic in a wide file, however narrow the
 * node's own parent is, and a walk from sibling to sibling is too: 20 000
 * comment lines above one Rust function took 15 s.
 *
 * SCANNED: C/C++ sources under analysis/, comments stripped, except
 * parent_cache.cpp, which answers from a cursor and falls back to these.
 *
 * Fix: `parse::parent_of(node)`, `parse::siblings_before(node)` and
 * `parse::siblings_after(node)` (analysis/include/analysis/parse/parent_cache.hpp);
 * when the parent is at hand, `parse::children(parent)`.
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = 'analysis/**/*.{c,cc,cpp,h,hpp}';
const CALL = /\bts_node_(?:parent|(?:prev|next)_(?:named_)?sibling)\b/g;
const CACHE = 'analysis/src/parse/parent_cache.cpp';

export const name = 'root-walks';
export const describe =
  "no node's parent or sibling asked of tree-sitter: each walks from the root";

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    if (rel === CACHE) continue;
    const code = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
    for (const match of code.matchAll(CALL)) {
      findings.push({
        file: rel,
        line: code.slice(0, match.index).split('\n').length,
        message:
          `\`${match[0]}\` walks from the root and scans every level: once per item, quadratic. ` +
          'Use parse::parent_of, parse::siblings_before or parse::siblings_after ' +
          '(analysis/parse/parent_cache.hpp). Guard: scripts/lint/root-walks.ts',
      });
    }
  }
  return findings;
}

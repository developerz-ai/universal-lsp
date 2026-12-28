/**
 * Tree-sitter reads through a null node: `ts_node_child_by_field_name(node, ..)` and
 * `ts_node_type(node)` of a part that the code has not end the process. Every part is missing in
 * some half-typed file, also one that the grammar requires. `record Square(double` at the end of a
 * Java file ended 1.5.1, and `(...args) => {}` a build of 1.6: fourteen files had a `field()` of
 * their own, and most did not ask.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, daemon/, cli/, comments stripped. Flagged are
 * `ts_node_child_by_field_name` anywhere, and a function `field(TSNode, ..)` or `type_of(TSNode)`
 * that is not a member of a class, for that is a copy of the one that asks.
 *
 * Fix: `analysis::parse::field(node, "name")` and `analysis::parse::type_of(node)`
 * (analysis/include/analysis/parse/node_parts.hpp), or `using parse::field;`.
 */

import { cppCode } from '../lib/cpp-code.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const SCAN = '{engine,analysis,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';
const RAW = /\bts_node_child_by_field_name\s*\(/g;
const COPY = /^(?:(?:static|inline|constexpr) )*[\w:]+ (field|type_of)\(TSNode\b/gm;
const HELPER = 'analysis/include/analysis/parse/node_parts.hpp';

export const name = 'node-parts';
export const describe =
  'a part of a syntax node is read by the helper that asks whether it is there';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (rel === HELPER) continue;
    const code = cppCode(tree.text(rel));
    const found = [...code.matchAll(RAW), ...code.matchAll(COPY)];
    for (const match of found.sort((a, b) => a.index - b.index)) {
      const what = match[1] ? `a \`${match[1]}()\` of its own` : '`ts_node_child_by_field_name`';
      findings.push({
        file: rel,
        line: code.slice(0, match.index).split('\n').length,
        message:
          `${what}: tree-sitter reads through a null node, and in half-typed code any part may be ` +
          'one. Use parse::field / parse::type_of (analysis/parse/node_parts.hpp), which ask. ' +
          'Guard: scripts/lint/node-parts.ts',
      });
    }
  }
  return findings;
}

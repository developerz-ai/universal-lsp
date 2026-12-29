/**
 * Tree-sitter reads through a null node: `ts_node_child_by_field_name(node, ..)` and
 * `ts_node_type(node)` of a part that the code has not end the process. Every part is missing in
 * some half-typed file, also one that the grammar requires. `record Square(double` at the end of a
 * Java file ended 1.5.1, and `(...args) => {}` a build of 1.6: fourteen files had a `field()` of
 * their own, and most did not ask.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, daemon/, cli/, comments stripped. Flagged are
 * - `ts_node_child_by_field_name`, anywhere;
 * - `ts_node_is_null(n) ? "" : ts_node_type(n)`, which is `type_of(n)` written out;
 * - a function or a lambda `field(TSNode, ..)` or `type_of(TSNode)`: a copy, which may not ask. Not
 *   a member function that is `const`: it has a rule or a source of its own (Generator::field).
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
const WRITTEN_OUT =
  /\bts_node_is_null\((\w+)\)\s*\?\s*(?:""|(?:std::string_view|Text)\{\})\s*:\s*(?:[\w:]+\()?ts_node_type\(\1\)/g;
// `TSNode n` or `TSNode` alone is a parameter; `return type_of(TSNode{})` is a call.
const FUNCTION =
  /[\w:>]\s+(field|type_of)\(\s*(?:const\s+)?TSNode(?:\s+\w+)?\s*(?:,[^)]*)?\)(?!\s*const\b)/g;
const LAMBDA = /\b(field|type_of)\s*=\s*\[[^\]]*\]\s*\(\s*(?:const\s+)?TSNode\b[^)]*\)/g;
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
    const found = [
      ...[...code.matchAll(RAW)].map((m) => ({
        at: m.index,
        what: '`ts_node_child_by_field_name`',
      })),
      ...[...code.matchAll(WRITTEN_OUT)].map((m) => ({
        at: m.index,
        what: '`type_of()` written out',
      })),
      ...[...code.matchAll(FUNCTION), ...code.matchAll(LAMBDA)]
        // From the name on: what stands before it may begin on the line above.
        .map((m) => ({
          at: m.index + m[0].indexOf(m[1] ?? ''),
          what: `a \`${m[1]}()\` of its own`,
        })),
    ];
    for (const { at, what } of found.sort((a, b) => a.at - b.at)) {
      findings.push({
        file: rel,
        line: code.slice(0, at).split('\n').length,
        message:
          `${what}: tree-sitter reads through a null node, and in half-typed code any part may be ` +
          'one. Use parse::field / parse::type_of (analysis/parse/node_parts.hpp), which ask. ' +
          'Guard: scripts/lint/node-parts.ts',
      });
    }
  }
  return findings;
}

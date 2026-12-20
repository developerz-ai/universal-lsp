/**
 * `ts_node_child(node, i)`, `ts_node_named_child(node, i)`,
 * `ts_node_field_name_for_child(node, i)` and
 * `ts_node_field_name_for_named_child(node, i)` count from the node's first child on
 * every call: in a loop over `i` they cost O(children²). A C file of 8 000
 * comment lines (each a child of the root) took 0.7 s to read its functions;
 * nothing but a profile showed why.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, daemon/, cli/, comments
 * stripped. A literal index (`ts_node_named_child(node, 0)`) is one step and
 * passes; any other index is flagged, except in children.hpp itself, which
 * reads a narrow node (fewer than `kWideNode` children) by index.
 *
 * Fix: `analysis::parse::children(node)` / `named_children(node)`
 * (analysis/include/analysis/parse/children.hpp), a cursor; its iterator's
 * `field()` is the child's field name.
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';
const CALL = /\b(ts_node_child|ts_node_named_child|ts_node_field_name_for(?:_named)?_child)\s*\(/g;
const LITERAL = /^\s*\d+[uU]?\s*$/;
const HELPER = 'analysis/include/analysis/parse/children.hpp';

export const name = 'indexed-children';
export const describe = 'no child read by a computed index: a loop over it is quadratic';

/** The second argument of the call whose `(` is at `open`, or undefined. */
function indexArgument(code: string, open: number): string | undefined {
  let depth = 0;
  let start = -1;
  for (let i = open; i < code.length; i += 1) {
    const c = code[i];
    if (c === '(') depth += 1;
    else if (c === ')') {
      depth -= 1;
      if (depth === 0) return start < 0 ? undefined : code.slice(start, i);
    } else if (c === ',' && depth === 1) {
      if (start >= 0) return code.slice(start, i); // a third argument follows
      start = i + 1;
    }
  }
  return undefined;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    if (rel === HELPER) continue;
    const code = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
    for (const match of code.matchAll(CALL)) {
      const index = indexArgument(code, match.index + match[0].length - 1);
      if (index === undefined || LITERAL.test(index)) continue;
      findings.push({
        file: rel,
        line: code.slice(0, match.index).split('\n').length,
        message:
          `\`${match[1]}(…, ${index.trim()})\` walks from the first child on every call: ` +
          'in a loop, quadratic. Step with parse::children / parse::named_children ' +
          '(analysis/parse/children.hpp). Guard: scripts/lint/indexed-children.ts',
      });
    }
  }
  return findings;
}

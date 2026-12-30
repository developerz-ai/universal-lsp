/**
 * An extraction query hangs few patterns from the root of the file.
 *
 * WHY THIS IS MECHANICAL: `(program (lexical_declaration ...))` reads as "at the top level", and is
 * a match that stays open until the file ends, one for each alternative; tree-sitter compares all
 * open matches at every node. Nine more of them made TypeScript's facts query a tenth slower, and
 * no test said so: what it finds was right. The 25 that it had cost it another eighth.
 *
 * SCANNED: tags, facts, locals and injections of every plugin. Counted: a pattern that starts at
 * the root node of the grammar, once for each alternative of the list in it.
 *
 * Fix: start at the declaration and ask for its parent, which is open for that declaration alone:
 *   ((lexical_declaration (variable_declarator name: (identifier) @name) @definition.constant) @_top
 *     (#has-parent? @_top program export_statement))
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const SCAN = 'plugins/*/queries/{tags,facts,locals,injections}.scm';
const ROOTS = [
  'program',
  'source_file',
  'translation_unit',
  'compilation_unit',
  'document',
  'chunk',
  'stylesheet',
];
/** Where `module` is the file, and not a declaration in one. */
const FILE_IS_MODULE = /^plugins\/(python|starlark|elm|haskell)\//;
/** The most that a query has today: PHP, whose query is no faster without them. */
export const MOST = 6;

export const name = 'root-patterns';
export const describe = `an extraction query keeps at most ${MOST} matches open for the whole file`;

/** Where what opens at `at` ends: behind its bracket. Strings and comments are passed over. */
function endOf(text: string, at: number): number {
  let depth = 0;
  for (let i = at; i < text.length; i++) {
    const c = text[i];
    if (c === ';') {
      const line = text.indexOf('\n', i);
      if (line === -1) break;
      i = line;
    } else if (c === '"') {
      for (i++; i < text.length && text[i] !== '"'; i++) if (text[i] === '\\') i++;
    } else if (c === '(' || c === '[') {
      depth++;
    } else if ((c === ')' || c === ']') && --depth === 0) {
      return i + 1;
    }
  }
  return text.length;
}

/** The alternatives of the first `[...]` directly in the pattern at `at`; 1 where it has none. */
function alternatives(text: string, at: number): number {
  const end = endOf(text, at);
  for (let i = at + 1; i < end; i++) {
    if (text[i] === '(') return 1; // one child: `(program (class ...))`
    if (text[i] !== '[') continue;
    const close = endOf(text, i) - 1;
    let count = 0;
    for (let k = i + 1; k < close; k++) {
      if (text[k] === '(' || text[k] === '[') {
        count++;
        k = endOf(text, k) - 1;
      }
    }
    return Math.max(count, 1);
  }
  return 1;
}

/** How many matches of `query` are open from the first node of a file to its last. */
export function openAtRoot(query: string, roots: readonly string[]): number {
  let open = 0;
  const start = new RegExp(`^\\((?:${roots.join('|')})\\b`);
  for (let i = 0; i < query.length; i++) {
    if (query[i] === ';') {
      const line = query.indexOf('\n', i);
      if (line === -1) break;
      i = line;
      continue;
    }
    if (query[i] !== '(') continue;
    // `((program ...) (#eq? ...))`: the predicates stand around the pattern.
    const at = query[i + 1] === '(' ? i + 1 : i;
    if (start.test(query.slice(at, at + 40))) open += alternatives(query, at);
    i = endOf(query, i) - 1;
  }
  return open;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const file of tree.files(SCAN)) {
    const roots = FILE_IS_MODULE.test(file) ? [...ROOTS, 'module'] : ROOTS;
    const open = openAtRoot(tree.text(file), roots);
    if (open <= MOST) continue;
    findings.push({
      file,
      line: 1,
      message:
        `${open} matches stay open for the whole file, at most ${MOST} may. Start the pattern at ` +
        'the declaration and ask `#has-parent?` for the root. Guard: scripts/lint/root-patterns.ts',
    });
  }
  return findings;
}

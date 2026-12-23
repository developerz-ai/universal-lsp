/**
 * The kinds of a definition are one closed list (ADR 0025), and a kind added to it
 * must reach everything that asks about kinds. Twelve files once spelled out "the
 * kinds that are types", and `struct` and `enum` were missing from every one.
 *
 * Two shapes hide a new kind from the compiler, and both are refused:
 *   - a condition that compares with two or more kinds of one role
 *     (`k == DefKind::class_ || k == DefKind::type`): ask `names_type`,
 *     `owns_members`, `callable` or `holds_value`, whose switch has no `default`;
 *   - a `default:` in a switch over kinds: list them all, and `-Wswitch` finds the
 *     new one.
 *
 * SCANNED: C++ under engine/, analysis/, daemon/, cli/, comments stripped. Comparing
 * with one kind (`k != DefKind::module`) passes.
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,daemon,cli}/**/*.{cpp,hpp}';
const KIND = '(?:DefKind|NodeKind|DefinitionKind)';
const COMPARED = new RegExp(`[=!]=\\s*(?:\\w+::)*${KIND}::(\\w+)`, 'g');
const SWITCH = /\bswitch\s*\(/g;
const CASE = new RegExp(`\\bcase\\s+(?:\\w+::)*${KIND}::`);

const ROLES: Record<string, string[]> = {
  'names_type or owns_members': ['class_', 'struct_', 'interface', 'enum_', 'type'],
  callable: ['function', 'method'],
};

export const name = 'kind-lists';
export const describe = 'no private list of kinds: a kind added later would be missing from it';

/** What the `{` at or after `from` holds at its own level, nested blocks left out. */
function block(code: string, from: number): string {
  let depth = 0;
  let out = '';
  for (let i = code.indexOf('{', from); i >= 0 && i < code.length; i += 1) {
    const c = code[i];
    if (c === '{') depth += 1;
    else if (c === '}') {
      depth -= 1;
      if (depth === 0) return out;
    } else if (depth === 1) out += c;
  }
  return out;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    const code = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
    const line = (at: number) => code.slice(0, at).split('\n').length;
    let at = 0;
    for (const statement of code.split(/[;{}]/)) {
      const kinds = [...statement.matchAll(COMPARED)];
      for (const [ask, role] of Object.entries(ROLES)) {
        const listed = kinds.filter((m) => role.includes(m[1] ?? ''));
        const first = listed[0];
        if (first && new Set(listed.map((m) => m[1])).size > 1) {
          findings.push({
            file: rel,
            line: line(at + first.index),
            message:
              `lists kinds (${listed.map((m) => m[1]).join(', ')}): one added later is missing ` +
              `here. Ask ${ask} (analysis/extract/vocabulary.hpp). ` +
              'Guard: scripts/lint/kind-lists.ts',
          });
        }
      }
      at += statement.length + 1;
    }
    for (const match of code.matchAll(SWITCH)) {
      const body = block(code, match.index);
      if (CASE.test(body) && /\bdefault\s*:/.test(body)) {
        findings.push({
          file: rel,
          line: line(match.index),
          message:
            'a switch over kinds has a `default:`, which hides a new kind from the compiler. ' +
            'List every kind. Guard: scripts/lint/kind-lists.ts',
        });
      }
    }
  }
  return findings;
}

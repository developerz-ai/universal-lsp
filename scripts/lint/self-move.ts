/**
 * `x = keep ? std::move(x) : std::move(y);` moves `x` into itself. A standard container is
 * empty after that, what holds it is not told, and no compiler warns. An answer that said it had
 * one definition had none, and to index ktor read past the end of the list, with every suite
 * green: only a run on large projects showed it (docs/engine/real-projects.md).
 *
 * SCANNED: C/C++ sources under engine/, analysis/, graph-lite/, daemon/, cli/, comments
 * stripped. A move that is given to a call (`x = f(std::move(x))`) is none: that makes another.
 *
 * Fix: `if (!keep) { x = std::move(y); }`.
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,graph-lite,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';
const ASSIGNED = /(?<![\w.>])(\w+(?:(?:\.|->)\w+)*) = ([^;{}]*);/g;

export const name = 'self-move';
export const describe = 'no `x = c ? std::move(x) : y`: a container moved into itself is empty';

const isOperand = (value: string, variable: string): boolean => {
  const move = `std::move(${variable})`;
  for (let at = value.indexOf(move); at !== -1; at = value.indexOf(move, at + 1)) {
    const before = value.slice(0, at).trimEnd();
    const after = value.slice(at + move.length).trimStart();
    if (/(^|\?|(?<!:):)$/.test(before) && /^($|:(?!:))/.test(after)) return true;
  }
  return false;
};

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    const code = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
    if (!code.includes('std::move')) continue;
    for (const match of code.matchAll(ASSIGNED)) {
      const [, variable = '', value = ''] = match;
      if (!isOperand(value, variable)) continue;
      findings.push({
        file: rel,
        line: code.slice(0, match.index).split('\n').length,
        message:
          `\`${variable}\` is moved into itself, and is empty after that. ` +
          `Assign it only where it changes: \`if (…) { ${variable} = …; }\`. ` +
          'Guard: scripts/lint/self-move.ts',
      });
    }
  }
  return findings;
}

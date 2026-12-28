/**
 * SQLite is an EXPORT format only (plan 101 slice 21, F12; ADR 0011 amendment):
 * `ulsp export --sqlite` writes a database for ad-hoc SQL and nothing reads one
 * back. The day a query path opens SQLite, the 100x-slower recursive-CTE
 * traversal spec §2 rejects is one convenience away.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, daemon/, cli/, comments
 * stripped. ALLOWED: engine/src/export/ (the exporter). Pinned here: widening
 * it is an ADR change.
 *
 * Fix: answer from the index (engine/index/queries.hpp). A new export format
 * goes in engine/src/export/.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';

export const ALLOWED = ['engine/src/export/'];

const SQLITE = /(#\s*include\s*[<"]sqlite3\.h[>"]|\bsqlite3_\w+)/;

export const name = 'sqlite-boundary';
export const describe =
  'SQLite is called from engine/src/export/ only: an export format, never a query path (spec §2)';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (ALLOWED.some((prefix) => rel.startsWith(prefix))) continue;
    const code = stripComments(tree.text(rel));
    code.forEach((line, index) => {
      const match = SQLITE.exec(line);
      if (!match) return;
      findings.push({
        file: rel,
        line: index + 1,
        message:
          `\`${match[1]}\` uses SQLite outside engine/src/export/: SQLite is an export format, ` +
          'never a source of truth or a query path (spec §2, ADR 0011). Answer from the index. ' +
          'Guard: scripts/lint/sqlite-boundary.ts',
      });
    });
  }
  return findings;
}

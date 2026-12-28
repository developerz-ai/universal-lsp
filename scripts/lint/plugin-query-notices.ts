/**
 * A plugin's highlights.scm copied from a grammar carries that grammar's
 * copyright and license, and names the third_party/manifest.json row it is from.
 *
 * WHY THIS IS MECHANICAL: the file is committed here and compiled into the
 * binary. Its license asks for the notice to travel with the copy, and the
 * manifest's own check (vendored-licenses) sees only what is fetched.
 *
 * Fix: start the file with
 *   ; From <owner>/<repo> (<SPDX>, <row> in third_party/manifest.json): <path>
 *   ; Copyright ...            (as the grammar's license file has it)
 *   ; SPDX-License-Identifier: <SPDX>
 * or, for a file written here, with `; Authored here: <why>`.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { loadManifest } from '../vendor/manifest.ts';

const GUARD = 'Guard: scripts/lint/plugin-query-notices.ts';
const ORIGIN = /^; From [\w.-]+\/[\w.-]+ \(([\w.-]+), ([\w-]+) in third_party\/manifest\.json\)/;

/** CC0 waives copyright: there is no holder to name. */
const NO_HOLDER = ['CC0-1.0'];

export const name = 'plugin-query-notices';
export const describe =
  'every plugins/*/queries/highlights.scm names its origin, copyright and license, or says it was written here';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const rows = new Map((await loadManifest(root)).dependencies.map((d) => [d.name, d.spdx]));
  const findings: Finding[] = [];
  for (const file of tree.files('plugins/*/queries/highlights.scm')) {
    const text = tree.text(file).replaceAll('\r\n', '\n');
    if (text.startsWith('; Authored here: ')) continue;
    const at = (message: string) =>
      findings.push({ file, line: 1, message: `${message} ${GUARD}` });
    // The header: the comment block the file opens with.
    const header = text.slice(0, text.search(/^(?!;)/m));
    const origin = ORIGIN.exec(header);
    if (!origin) {
      at(
        'says neither where it was copied from (`; From <repo> (<SPDX>, <row> in ...`) nor `; Authored here: <why>`.',
      );
      continue;
    }
    const [, spdx, row] = origin as unknown as [string, string, string];
    const licensed = rows.get(row);
    if (licensed === undefined) at(`names row "${row}", which the manifest does not define.`);
    else if (licensed !== spdx) at(`says ${spdx}, but row "${row}" is ${licensed}.`);
    if (!header.includes(`\n; SPDX-License-Identifier: ${spdx}\n`)) {
      at(`has no \`; SPDX-License-Identifier: ${spdx}\` line.`);
    }
    if (!NO_HOLDER.includes(spdx) && !/^; Copyright \S/m.test(header)) {
      at(`has no \`; Copyright ...\` line: copy it from the license file of row "${row}".`);
    }
  }
  return findings;
}

/**
 * Every relative link in a markdown file resolves to a real path, and its `#anchor`
 * to a heading there.
 *
 * Docs rot silently: an index keeps listing a file someone renamed, and the next
 * agent concludes the documentation is unreliable and stops reading it. A dead
 * link is the cheapest possible detection of that, and it costs nothing to run.
 *
 * Not checked: external URLs (network in the gate is a flake source), anchors into
 * a file that is not markdown (`x.cpp#L10`), and anything inside a fenced code
 * block — a link template in an example is not a claim that the path exists.
 */

import { relative, resolve } from 'node:path';
import { REPO_ROOT } from '../lib/git.ts';
import { type Finding, lines } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

// third_party/: upstream docs link into upstream trees we do not vendor.
const SKIP_DIR = /^(build|node_modules|tmp|\.git)\/|(^|\/)third_party\//;
const LINK = /\[[^\]]*\]\(([^)]+)\)/g;

export const name = 'doc-links';
export const describe = 'every relative markdown link and its anchor resolve';

function isExternal(target: string): boolean {
  return /^([a-z]+:)?\/\//.test(target) || target.startsWith('mailto:');
}

/** The ids GitHub gives the headings of a markdown file, and any `<a id="…">` in it. */
export function anchors(text: string[]): Set<string> {
  const ids = new Set<string>();
  const seen = new Map<string, number>();
  let inFence = false;
  for (const line of text) {
    if (line.trimStart().startsWith('```')) inFence = !inFence;
    if (inFence) continue;
    for (const m of line.matchAll(/<a (?:id|name)="([^"]+)"/g)) ids.add(m[1] as string);
    const heading = line.match(/^#{1,6}\s+(.+?)\s*#*$/)?.[1];
    if (heading === undefined) continue;
    const slug = heading
      .replace(/\[([^\]]*)\]\([^)]*\)/g, '$1') // a link's text
      .toLowerCase()
      .replace(/[^\p{L}\p{N}\p{M}\p{Pc}\- ]/gu, '')
      .replaceAll(' ', '-');
    const times = seen.get(slug) ?? 0;
    seen.set(slug, times + 1);
    ids.add(times === 0 ? slug : `${slug}-${times}`);
  }
  return ids;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  const known = new Map<string, Promise<Set<string>>>();
  const anchorsOf = (path: string) => {
    const ids = known.get(path) ?? lines(path).then(anchors);
    known.set(path, ids);
    return ids;
  };

  for (const rel of tree.files('**/*.md')) {
    if (SKIP_DIR.test(rel)) continue;
    const dir = rel.includes('/') ? rel.slice(0, rel.lastIndexOf('/')) : '';

    let inFence = false;

    for (const [i, text] of tree.lines(rel).entries()) {
      if (text.trimStart().startsWith('```')) {
        inFence = !inFence;
        continue;
      }
      if (inFence) continue;

      for (const match of text.matchAll(LINK)) {
        const raw = (match[1] ?? '').trim();
        if (!raw || isExternal(raw)) continue;

        const [path = '', fragment] = raw.split('#');
        const target = path.replace(/^\.\//, '');
        const resolved =
          target === ''
            ? resolve(root, rel)
            : target.startsWith('/')
              ? resolve(root, `.${target}`)
              : resolve(root, dir, target);

        // Bun.file().size is 0 for a directory as well as a missing file, so ask
        // the filesystem about both shapes rather than trusting one probe.
        const exists =
          Bun.file(resolved).size > 0 ||
          Bun.file(`${resolved.replace(/\/$/, '')}/README.md`).size > 0;

        if (exists) {
          if (!fragment || !resolved.endsWith('.md')) continue;
          if ((await anchorsOf(resolved)).has(fragment)) continue;
          findings.push({
            file: rel,
            line: i + 1,
            message:
              `dead anchor "${raw}": ${relative(root, resolved)} has no heading with the id ` +
              `"${fragment}". Fix the anchor or the heading. Guard: scripts/lint/doc-links.ts`,
          });
          continue;
        }
        findings.push({
          file: rel,
          line: i + 1,
          message:
            `dead link "${raw}" → ${relative(root, resolved)} does not exist. ` +
            `Fix the path or delete the link — a stale index teaches the next reader ` +
            `to stop trusting the docs. Guard: scripts/lint/doc-links.ts`,
        });
      }
    }
  }

  return findings;
}

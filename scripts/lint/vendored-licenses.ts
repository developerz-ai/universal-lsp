/**
 * Every vendored directory is accounted for: a manifest row, a pin, a LICENSE file
 * beside the code, and a license we may ship inside a static binary.
 *
 * WHY THIS IS MECHANICAL: vendoring is copy-paste of someone else's code into a
 * binary we distribute. A directory with no row has no known origin and cannot be
 * re-synced; a row with no pin silently changes code on the next sync; a missing
 * LICENSE file or a copyleft SPDX id is a distribution problem found by a lawyer,
 * not a test. scripts/vendor/sync.ts writes all of this — the guard proves it was run.
 *
 * Scanned: third_party/manifest.json and the directories under third_party/.
 * `third_party/grammars/` is a grouping directory: its CHILDREN are the rows.
 */
import { existsSync, readdirSync, statSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { loadManifest, MANIFEST, pinProblem, SPDX_ALLOWLIST } from '../vendor/manifest.ts';

export const name = 'vendored-licenses';
export const describe =
  'every third_party/ dir has a pinned manifest row, a LICENSE, an allowed SPDX';

const THIRD_PARTY = 'third_party';
/** Directories whose children, not themselves, are vendored dependencies. */
export const GROUP_DIRS = ['third_party/grammars'];

function subdirs(root: string, rel: string): string[] {
  const abs = join(root, rel);
  if (!existsSync(abs)) return [];
  return readdirSync(abs)
    .filter((entry) => statSync(join(abs, entry)).isDirectory())
    .map((entry) => `${rel}/${entry}`);
}

/** Every directory that must correspond to exactly one manifest row. */
function vendoredDirs(root: string): string[] {
  const dirs: string[] = [];
  for (const dir of subdirs(root, THIRD_PARTY)) {
    if (GROUP_DIRS.includes(dir)) dirs.push(...subdirs(root, dir));
    else dirs.push(dir);
  }
  return dirs.sort();
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  if (!existsSync(join(root, THIRD_PARTY))) return [];
  const at = (message: string): Finding => ({
    file: MANIFEST,
    line: 1,
    message: `${message} Guard: scripts/lint/vendored-licenses.ts`,
  });

  let manifest: Awaited<ReturnType<typeof loadManifest>>;
  try {
    manifest = await loadManifest(root);
  } catch (e) {
    return [at(`${(e as Error).message}. Every vendored dir needs a row there.`)];
  }

  const findings: Finding[] = [];
  const seen = new Set<string>();
  const allowed: readonly string[] = SPDX_ALLOWLIST;

  for (const dep of manifest.dependencies) {
    const label = `row "${dep.name}" (${dep.path})`;
    if (seen.has(dep.path)) findings.push(at(`${label}: path listed twice.`));
    seen.add(dep.path);

    if (!allowed.includes(dep.spdx)) {
      findings.push(
        at(
          `${label}: SPDX "${dep.spdx}" is not in the allowlist {${allowed.join(', ')}}. ` +
            'Pick a permissively licensed alternative, or get the license reviewed first.',
        ),
      );
    }
    const pin = pinProblem(dep);
    if (pin) findings.push(at(`${label}: unpinned — ${pin}.`));

    if (!existsSync(join(root, dep.path))) {
      findings.push(
        at(`${label}: directory missing. Run: bun run scripts/vendor/sync.ts ${dep.name}`),
      );
      continue;
    }
    const license = join(root, dep.path, 'LICENSE');
    if (!existsSync(license) || statSync(license).size === 0) {
      findings.push({
        file: `${dep.path}/LICENSE`,
        line: 1,
        message:
          `missing or empty — upstream's license must ship beside its code. ` +
          `Run: bun run scripts/vendor/sync.ts ${dep.name}. Guard: scripts/lint/vendored-licenses.ts`,
      });
    }
  }

  for (const dir of vendoredDirs(root)) {
    if (seen.has(dir)) continue;
    findings.push({
      file: dir,
      line: 1,
      message:
        `vendored directory with no row in ${MANIFEST} — origin, pin and license unknown. ` +
        'Add a row and run scripts/vendor/sync.ts, or delete the directory. ' +
        'Guard: scripts/lint/vendored-licenses.ts',
    });
  }

  return findings;
}

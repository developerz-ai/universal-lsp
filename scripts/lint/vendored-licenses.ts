/**
 * Every third-party row in third_party/manifest.json is shippable: pinned by
 * content, under a license we may ship inside a static binary, with its license
 * file named inside the archive — and no fetched third-party code is committed.
 * The manifest's `authored` list names committed files we wrote ourselves: an
 * example plugin a consumer copies, not an upstream archive with a sha256.
 *
 * WHY THIS IS MECHANICAL: the build compiles someone else's code into a binary we
 * distribute. A row with no sha256 silently changes code when upstream re-uploads;
 * a copyleft SPDX id is a distribution problem found by a lawyer, not a test; a
 * file committed under third_party/ is code with no pin at all.
 *
 * Offline by design: it reads the manifest, never the network. That the archive
 * really holds the license file is checked where the archive exists — at
 * configure time (cmake/ThirdParty.cmake fails naming the row).
 */
import { existsSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT, trackedFiles } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import {
  type Dependency,
  licensePath,
  loadManifest,
  MANIFEST,
  pinProblem,
  SPDX_ALLOWLIST,
} from '../vendor/manifest.ts';

export const name = 'vendored-licenses';
export const describe =
  'every third_party/manifest.json row is sha256-pinned, allowlisted, license-located; nothing vendored is committed';

/**
 * Committed files we wrote, declared in the manifest. They live under
 * `third_party/` to show integrators the real load path, but have no upstream
 * archive or sha256: pinning them would be a lie. A file is only allowed here
 * while it exists and stays inside `third_party/`.
 */
function authoredProblems(root: string, manifest: { authored?: unknown }): string[] {
  const authored = manifest.authored;
  if (authored === undefined) return [];
  if (!Array.isArray(authored) || authored.some((f) => typeof f !== 'string'))
    return ['`authored` must be a list of repo-relative file paths.'];
  const problems: string[] = [];
  for (const file of authored as string[]) {
    if (!file.startsWith('third_party/') || file.split('/').includes('..'))
      problems.push(`authored file "${file}" must stay inside third_party/.`);
    else if (!existsSync(join(root, file)))
      problems.push(`authored file "${file}" does not exist; remove it from the manifest.`);
  }
  return problems;
}

const GUARD = 'Guard: scripts/lint/vendored-licenses.ts';

/** Problems with a row's query paths: unknown `@row` references, missing repo files. */
function queryProblems(root: string, dep: Dependency, rows: Set<string>): string[] {
  const problems: string[] = [];
  for (const lang of dep.languages ?? []) {
    for (const query of lang.tags) {
      const ref = query.match(/^@([^/]+)\//);
      if (ref) {
        if (!rows.has(ref[1] as string)) {
          problems.push(`query ${query} names row "${ref[1]}", which the manifest does not define`);
        }
      } else if (!existsSync(join(root, query))) {
        problems.push(`query ${query} is repo-relative but does not exist`);
      }
    }
  }
  return problems;
}

/**
 * `tracked`: files git tracks under third_party/. Defaults to the real repo's;
 * tests pass their own because a fixture tree is not a repository.
 */
export async function run(root: string = REPO_ROOT, tracked?: string[]): Promise<Finding[]> {
  const at = (message: string): Finding => ({
    file: MANIFEST,
    line: 1,
    message: `${message} ${GUARD}`,
  });

  let manifest: Awaited<ReturnType<typeof loadManifest>>;
  try {
    manifest = await loadManifest(root);
  } catch (e) {
    return [at(`${(e as Error).message}. Every third-party dependency needs a row there.`)];
  }

  const findings: Finding[] = [];
  for (const problem of authoredProblems(root, manifest)) findings.push(at(problem));
  const authored = new Set(Array.isArray(manifest.authored) ? (manifest.authored as string[]) : []);
  const rows = new Set(manifest.dependencies.map((d) => d.name));
  const seen = new Set<string>();
  const allowed: readonly string[] = SPDX_ALLOWLIST;

  for (const dep of manifest.dependencies) {
    const label = `row "${dep.name}"`;
    if (seen.has(dep.name)) findings.push(at(`${label}: name listed twice.`));
    seen.add(dep.name);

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

    if (licensePath(dep) === null) {
      findings.push(
        at(
          `${label}: \`license\` must name a file inside the archive by a relative path ` +
            '(or `{extract, from, to}` with a relative `extract`).',
        ),
      );
    }
    for (const problem of queryProblems(root, dep, rows))
      findings.push(at(`${label}: ${problem}.`));
  }

  const committed = (tracked ?? (await trackedFiles(['third_party/']))).filter(
    (file) => file !== MANIFEST && !authored.has(file),
  );
  for (const file of committed) {
    findings.push({
      file,
      line: 1,
      message:
        'third-party code is fetched at configure time, never committed. Add or update a row ' +
        `in ${MANIFEST} (archive + sha256) and git rm this file. ${GUARD}`,
    });
  }

  return findings;
}

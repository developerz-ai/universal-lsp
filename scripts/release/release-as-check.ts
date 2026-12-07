#!/usr/bin/env bun
/**
 * `release-as` in release-please-config.json pins the NEXT version of a package.
 * It is how a version the commits would not produce gets cut (the first
 * releases, 1.0.0), and it is not consumed: left in place after that version is
 * tagged, every later release PR proposes the same version again. So the
 * release-PR workflow runs this first and stops when a pin names an existing tag.
 *
 *   bun run scripts/release/release-as-check.ts --tags <file: one tag per line>
 */
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok } from '../lib/log.ts';

export const CONFIG = 'release-please-config.json';

interface Package {
  component?: string;
  'include-component-in-tag'?: boolean;
  'release-as'?: string;
}
export interface ReleaseConfig {
  packages: Record<string, Package>;
}

/** The tag release-please creates for a package at a version. */
export function tagFor(pkg: Package, version: string): string {
  return pkg['include-component-in-tag'] === false ? `v${version}` : `${pkg.component}-v${version}`;
}

/** One message per `release-as` whose version is already tagged. Empty means none is stale. */
export function staleReleaseAs(config: ReleaseConfig, tags: string[]): string[] {
  const problems: string[] = [];
  for (const [dir, pkg] of Object.entries(config.packages)) {
    const pinned = pkg['release-as'];
    if (pinned === undefined) continue;
    const tag = tagFor(pkg, pinned);
    if (tags.includes(tag)) {
      problems.push(
        `${CONFIG}: package "${dir}" has "release-as": "${pinned}" but ${tag} is already tagged — delete that line (a \`chore:\` PR); until then every release PR for it proposes ${pinned} again`,
      );
    }
  }
  return problems;
}

if (import.meta.main) {
  const at = process.argv.indexOf('--tags');
  const tagsFile = process.argv[at + 1];
  if (at === -1 || !tagsFile) {
    fail('release-as-check: --tags <file> is required (one tag name per line)');
    process.exit(2);
  }
  const tags = (await Bun.file(tagsFile).text()).split('\n').filter((line) => line !== '');
  const config = (await Bun.file(`${REPO_ROOT}/${CONFIG}`).json()) as ReleaseConfig;
  const problems = staleReleaseAs(config, tags);
  for (const problem of problems) fail(problem);
  if (problems.length > 0) process.exit(1);
  ok(`release-as: no pin names one of the ${tags.length} existing tags`);
}

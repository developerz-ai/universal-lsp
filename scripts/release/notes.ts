#!/usr/bin/env bun
/**
 * The body of a GitHub release: the version's own changelog section (written by
 * the release PR), then how to install, upgrade and verify, then the checksums.
 * The prose is a template per product under .github/release-notes/; this fills
 * it. release.yml runs it after `sign`, so the table is the signed SHA256SUMS.
 *
 *   bun run scripts/release/notes.ts --tag v0.1.0 --sums dist/SHA256SUMS --out notes.md
 */
import { changesOf } from '../lib/changelog.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { ok } from '../lib/log.ts';

export class ReleaseNotesError extends Error {}

export interface Product {
  /** The tag without its product prefix and `v`: `0.1.0`, `0.2.0-rc.1`. */
  version: string;
  /** Repo-relative path of the file with the section of this version, which the release PR writes. */
  changelog: string;
  /** Repo-relative path of the release-notes template. */
  template: string;
}

/** Which product a tag releases. The two patterns are release.yml's triggers. */
export function productOf(tag: string): Product {
  const graphLite = tag.match(/^graph-lite-v(\d+\.\d+\.\d+(?:-[\w.]+)?)$/)?.[1];
  if (graphLite !== undefined) {
    return {
      version: graphLite,
      changelog: 'graph-lite/CHANGELOG.md',
      template: '.github/release-notes/graph-lite.md',
    };
  }
  const engine = tag.match(/^v(\d+\.\d+\.\d+(?:-[\w.]+)?)$/)?.[1];
  if (engine !== undefined) {
    return {
      version: engine,
      changelog: changesOf(engine),
      template: '.github/release-notes/ulsp.md',
    };
  }
  throw new ReleaseNotesError(
    `tag "${tag}" is neither vX.Y.Z nor graph-lite-vX.Y.Z — those are the two tag shapes release.yml runs on`,
  );
}

/**
 * The body under `## [X.Y.Z](…) (date)` (or `## X.Y.Z (date)`, a first release),
 * up to the next `## ` heading. The heading itself is dropped: the release has a
 * title.
 */
export function changelogSection(changelog: string, version: string, file: string): string {
  const lines = changelog.split('\n');
  const prefixes = [`## ${version}`, `## [${version}]`];
  const start = lines.findIndex((line) =>
    prefixes.some((prefix) => {
      if (!line.startsWith(prefix)) return false;
      const next = line[prefix.length];
      return next === undefined || next === ' ' || next === '(';
    }),
  );
  if (start === -1) {
    throw new ReleaseNotesError(
      `${file} has no "## ${version}" section — the release PR writes it; a tag pushed by hand has none. Release by merging the release PR (docs/engine/releasing.md)`,
    );
  }
  const rest = lines.slice(start + 1);
  const end = rest.findIndex((line) => line.startsWith('## '));
  const body = (end === -1 ? rest : rest.slice(0, end)).join('\n').trim();
  if (body === '') {
    throw new ReleaseNotesError(`${file}: the "## ${version}" section is empty`);
  }
  return body;
}

/** `SHA256SUMS` (`<hex>  <name>` per line) as a Markdown table, in file order. */
export function checksumsTable(sums: string): string {
  const rows = sums
    .split('\n')
    .filter((line) => line !== '')
    .map((line) => {
      const match = line.match(/^([0-9a-f]{64}) [ *](\S+)$/);
      if (!match) {
        throw new ReleaseNotesError(`SHA256SUMS: not a "<sha256>  <file>" line: ${line}`);
      }
      return `| \`${match[2]}\` | \`${match[1]}\` |`;
    });
  if (rows.length === 0) throw new ReleaseNotesError('SHA256SUMS lists no asset');
  return ['| Asset | SHA-256 |', '| --- | --- |', ...rows].join('\n');
}

/**
 * Replaces every `{{name}}`. A placeholder the template uses and nobody supplies
 * is an error: a release body with a literal `{{tag}}` in an install command is
 * published, and permanent.
 */
export function fill(template: string, values: Record<string, string>): string {
  return template.replace(/\{\{(\w+)\}\}/g, (_, key: string) => {
    const value = values[key];
    if (value === undefined) {
      throw new ReleaseNotesError(
        `release-notes template uses {{${key}}}, which is not one of: ${Object.keys(values).join(', ')}`,
      );
    }
    return value;
  });
}

export interface NotesInput {
  tag: string;
  template: string;
  changelog: string;
  sums: string;
}

export function renderNotes(input: NotesInput): string {
  const product = productOf(input.tag);
  return fill(input.template, {
    tag: input.tag,
    version: product.version,
    changelog: changelogSection(input.changelog, product.version, product.changelog),
    checksums: checksumsTable(input.sums),
  });
}

if (import.meta.main) {
  const arg = (flag: string): string => {
    const value = process.argv[process.argv.indexOf(flag) + 1];
    if (!process.argv.includes(flag) || !value) {
      throw new ReleaseNotesError(`notes: ${flag} <value> is required`);
    }
    return value;
  };
  const tag = arg('--tag');
  const product = productOf(tag);
  const notes = renderNotes({
    tag,
    template: await Bun.file(`${REPO_ROOT}/${product.template}`).text(),
    changelog: await Bun.file(`${REPO_ROOT}/${product.changelog}`).text(),
    sums: await Bun.file(arg('--sums')).text(),
  });
  await Bun.write(arg('--out'), notes);
  ok(`release notes for ${tag}: ${notes.split('\n').length} lines → ${arg('--out')}`);
}

/**
 * tests/corpus/manifest.json — the pinned real repositories QA indexes (plan 101
 * slice 23 §Corpus). Three row shapes:
 *   - fetched: `url` + `tag` + `commit` + `sha256` of GitHub's tarball at that commit
 *   - local:   `local` — a read-only sibling checkout, path relative to the main checkout
 *   - self:    this repository's working tree
 * Fetched only by `bin/qa corpus fetch` (dev / `bin/check --deep`), never by a build or at runtime.
 */
import { REPO_ROOT } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';
import { mayBuildProject } from './project-build.ts';

export const MANIFEST = 'tests/corpus/manifest.json';

export interface CorpusRepo {
  name: string;
  url?: string;
  tag?: string;
  commit?: string;
  sha256?: string;
  local?: string;
  self?: boolean;
  /** Index only this subdirectory (TypeScript's `src/`, a kubernetes subset). */
  subdir?: string;
  /** Languages the repo is chosen to exercise (documentation, and the report's column). */
  languages: string[];
  /** Smoked by `bin/check --deep` (scripts/lib/deep.ts). */
  deep?: boolean;
  /** The SCIP indexer `bin/qa scip` grounds accuracy on. */
  scip?: ScipSpec;
}

/** One pinned file of an indexer, installed under the name `as`. */
export interface ScipDownload {
  as: string;
  url: string;
  sha256: string;
  /** How the download wraps the file; plain when absent. */
  unpack?: 'gz' | 'tar.gz';
}

/** How to run an indexer; scip-indexer.ts documents the tokens `commands` may use. */
export interface ScipSpec {
  /** name@version. Without `downloads`, an npm package of tests/corpus/scip/npm. */
  indexer: string;
  downloads?: ScipDownload[];
  commands: string[][];
  /** The only part of the tree indexed and scored; the whole tree when absent. */
  scope?: string;
  /** What the indexer counts when its documents do not say. */
  encoding?: 'utf-8' | 'utf-16' | 'utf-32';
  /** C/C++: the flags `{compdb}` compiles every source in scope with. */
  compileFlags?: string[];
  /** The indexer executes the project's own build scripts: only behind --allow-project-build. */
  runsProjectBuild?: boolean;
}

export interface Manifest {
  comment?: string;
  repos: CorpusRepo[];
}

const NAME = /^[a-z0-9][a-z0-9._-]*$/;
const GITHUB = /^https:\/\/github\.com\/[\w.-]+\/[\w.-]+$/;

const DOWNLOAD =
  /^https:\/\/(?:github\.com\/[\w.-]+\/[\w.-]+\/releases\/download|repo1\.maven\.org\/maven2)\//;

/** The file is JSON: nothing in it has its declared type until checked. */
type Json = Record<string, unknown>;
const isObject = (v: unknown): v is Json =>
  typeof v === 'object' && v !== null && !Array.isArray(v);
const matches = (pattern: RegExp, v: unknown) => typeof v === 'string' && pattern.test(v);
const isStrings = (v: unknown): v is string[] =>
  Array.isArray(v) && v.length > 0 && v.every((x) => typeof x === 'string' && x !== '');
const isFlag = (v: unknown) => v === undefined || typeof v === 'boolean';

/** Every problem in one row's `scip`, each starting with the field's name. */
function scipErrors(s: Json): string[] {
  const errors: string[] = [];
  if (!matches(/^@?[\w./-]+@\d+[.-]\d+[.-]\d+$/, s.indexer))
    errors.push('indexer must pin an exact version (name@X.Y.Z)');
  if (!Array.isArray(s.commands) || s.commands.length === 0 || !s.commands.every(isStrings))
    errors.push('commands must list the argv of each command, as strings');
  if (
    s.scope !== undefined &&
    !(typeof s.scope === 'string' && s.scope.split('/').every((p) => p && p !== '.' && p !== '..'))
  )
    errors.push('scope must be a relative path inside the repo');
  if (s.encoding !== undefined && !matches(/^utf-(8|16|32)$/, s.encoding))
    errors.push('encoding must be utf-8, utf-16 or utf-32');
  if (s.compileFlags !== undefined && !isStrings(s.compileFlags))
    errors.push('compileFlags must list the compiler flags, as strings');
  if (!isFlag(s.runsProjectBuild)) errors.push('runsProjectBuild must be true or false');
  else if (
    s.runsProjectBuild !== true &&
    Array.isArray(s.commands) &&
    s.commands.every(isStrings)
  ) {
    const program = mayBuildProject(s.commands);
    if (program !== undefined)
      errors.push(
        `runsProjectBuild must be true: \`${program}\` may run the project's own code ` +
          '(scripts/qa/project-build.ts lists the commands that only read it)',
      );
  }
  if (s.downloads === undefined) return errors;
  if (!Array.isArray(s.downloads) || !s.downloads.every(isObject))
    return [...errors, 'downloads must be a list of objects'];
  for (const d of s.downloads) {
    if (!matches(/^[\w][\w.-]*$/, d.as)) errors.push('downloads[].as must be a plain file name');
    if (!matches(DOWNLOAD, d.url))
      errors.push('downloads[].url must be a GitHub release asset or a Maven Central file');
    if (!matches(/^[0-9a-f]{64}$/, d.sha256)) errors.push('downloads[].sha256 is not 64-hex');
    if (d.unpack !== undefined && !matches(/^(tar\.)?gz$/, d.unpack))
      errors.push('downloads[].unpack must be gz or tar.gz');
  }
  return errors;
}

/** Every problem in one row; `at` names it. */
function rowErrors(r: Json, at: string, pinning: boolean): string[] {
  const errors: string[] = [];
  if (!matches(NAME, r.name)) errors.push(`${at}: name must match ${NAME}`);
  if (!isFlag(r.self)) errors.push(`${at}: self must be true or false`);
  if (!isFlag(r.deep)) errors.push(`${at}: deep must be true or false`);
  const shapes = [r.url !== undefined, r.local !== undefined, r.self === true].filter(Boolean);
  if (shapes.length !== 1) errors.push(`${at}: exactly one of url / local / self`);
  if (!isStrings(r.languages)) errors.push(`${at}: list the languages it exercises, as strings`);
  if (r.url !== undefined) {
    if (!matches(GITHUB, r.url))
      errors.push(`${at}: url must be https://github.com/<owner>/<repo>`);
    if (!matches(/./, r.tag)) errors.push(`${at}: fetched rows need a tag, as a string`);
    if (!pinning && !matches(/^[0-9a-f]{40}$/, r.commit)) {
      errors.push(`${at}: commit is not a 40-hex sha (fix: bin/qa corpus fetch --pin ${r.name})`);
    }
    if (!pinning && !matches(/^[0-9a-f]{64}$/, r.sha256)) {
      errors.push(`${at}: sha256 is not 64-hex (fix: bin/qa corpus fetch --pin ${r.name})`);
    }
  }
  if (r.local !== undefined && !matches(/^[^/~]/, r.local)) {
    errors.push(`${at}: local must be relative to the main checkout (no personal paths)`);
  }
  if (r.subdir !== undefined && !matches(/^(?!.*\.\.)[^/]/, r.subdir)) {
    errors.push(`${at}: subdir must be a relative path inside the repo`);
  }
  if (r.deep === true && r.url === undefined) errors.push(`${at}: deep needs a fetched row`);
  if (r.scip !== undefined) {
    if (isObject(r.scip)) errors.push(...scipErrors(r.scip).map((e) => `${at}: scip.${e}`));
    else errors.push(`${at}: scip must be an object`);
  }
  return errors;
}

/** Every problem in the manifest; empty means valid. `pinning` tolerates empty pins. */
export function validateManifest(m: Manifest, pinning = false): string[] {
  const rows: unknown = isObject(m) ? m.repos : undefined;
  if (!Array.isArray(rows) || rows.length === 0) return ['manifest has no `repos`'];
  const errors: string[] = [];
  const seen = new Set<unknown>();
  for (const [i, r] of rows.entries()) {
    if (!isObject(r)) {
      errors.push(`repos[${i}] must be an object`);
      continue;
    }
    const at = `repos[${r.name ?? '?'}]`;
    if (seen.has(r.name)) errors.push(`${at}: duplicate name`);
    seen.add(r.name);
    errors.push(...rowErrors(r, at, pinning));
  }
  return errors;
}

export async function loadManifest(pinning = false): Promise<Manifest> {
  const m = (await Bun.file(`${REPO_ROOT}/${MANIFEST}`).json()) as Manifest;
  const errors = validateManifest(m, pinning);
  if (errors.length) throw new QaError(`${MANIFEST}:\n  ${errors.join('\n  ')}`);
  return m;
}

export async function saveManifest(m: Manifest): Promise<void> {
  await Bun.write(`${REPO_ROOT}/${MANIFEST}`, `${JSON.stringify(m, null, 2)}\n`);
}

/** GitHub's tarball for one commit. */
export function tarballUrl(r: CorpusRepo): string {
  if (!r.url || !r.commit) throw new QaError(`${r.name}: not a pinned fetched row`);
  const [owner, repo] = r.url.replace('https://github.com/', '').split('/');
  return `https://codeload.github.com/${owner}/${repo}/tar.gz/${r.commit}`;
}

/** The full commit and archive digest identify one fetched pin across worktrees. */
export function fetchedDir(corpus: string, r: CorpusRepo): string {
  if (!r.commit || !r.sha256) throw new QaError(`${r.name}: not a pinned fetched row`);
  return `${corpus}/${r.name}@${r.commit}-${r.sha256}`;
}

/** Picks the peeled commit out of `git ls-remote <url> <tag> <tag>^{}` output. */
export function peeledCommit(lsRemote: string, tag: string): string | null {
  const rows = lsRemote
    .trim()
    .split('\n')
    .map((l) => l.split('\t'))
    .filter((p) => p.length === 2);
  const peeled = rows.find(([, ref]) => ref === `refs/tags/${tag}^{}`);
  const plain = rows.find(([, ref]) => ref === `refs/tags/${tag}`);
  return (peeled ?? plain)?.[0] ?? null;
}

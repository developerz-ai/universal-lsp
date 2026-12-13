/**
 * tests/corpus/manifest.json — the pinned real repositories QA indexes (plan 101
 * slice 23 §Corpus). Three row shapes:
 *   - fetched: `url` + `tag` + `commit` + `sha256` of GitHub's tarball at that commit
 *   - local:   `local` — a read-only sibling checkout, path relative to the main checkout
 *   - self:    this repository's working tree
 * Fetched only by `bin/qa corpus fetch` (dev / nightly), never by a build or at runtime.
 */
import { REPO_ROOT } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';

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
  /** Run by the nightly workflow. */
  nightly?: boolean;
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
  /** The indexer executes the project's own build scripts: nightly only. */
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

/** Every problem in one row's `scip`, each starting with the field's name. */
function scipErrors(s: ScipSpec): string[] {
  const errors: string[] = [];
  if (!/^@?[\w./-]+@\d+[.-]\d+[.-]\d+$/.test(s.indexer ?? ''))
    errors.push('indexer must pin an exact version (name@X.Y.Z)');
  if (
    !Array.isArray(s.commands) ||
    s.commands.length === 0 ||
    !s.commands.every((c) => Array.isArray(c) && c.length > 0)
  )
    errors.push('commands must list the argv of each command');
  if (s.scope !== undefined && !s.scope.split('/').every((p) => p && p !== '.' && p !== '..'))
    errors.push('scope must be a relative path inside the repo');
  if (s.encoding !== undefined && !['utf-8', 'utf-16', 'utf-32'].includes(s.encoding))
    errors.push('encoding must be utf-8, utf-16 or utf-32');
  for (const d of s.downloads ?? []) {
    if (!/^[\w][\w.-]*$/.test(d.as ?? '')) errors.push('downloads[].as must be a plain file name');
    if (!DOWNLOAD.test(d.url ?? ''))
      errors.push('downloads[].url must be a GitHub release asset or a Maven Central file');
    if (!/^[0-9a-f]{64}$/.test(d.sha256 ?? '')) errors.push('downloads[].sha256 is not 64-hex');
    if (d.unpack !== undefined && !['gz', 'tar.gz'].includes(d.unpack))
      errors.push('downloads[].unpack must be gz or tar.gz');
  }
  return errors;
}

/** Every problem in the manifest; empty means valid. `pinning` tolerates empty pins. */
export function validateManifest(m: Manifest, pinning = false): string[] {
  const errors: string[] = [];
  if (!Array.isArray(m.repos) || m.repos.length === 0) return ['manifest has no `repos`'];
  const seen = new Set<string>();
  for (const r of m.repos) {
    const at = `repos[${r.name ?? '?'}]`;
    if (!NAME.test(r.name ?? '')) errors.push(`${at}: name must match ${NAME}`);
    if (seen.has(r.name)) errors.push(`${at}: duplicate name`);
    seen.add(r.name);
    const shapes = [r.url !== undefined, r.local !== undefined, r.self === true].filter(Boolean);
    if (shapes.length !== 1) errors.push(`${at}: exactly one of url / local / self`);
    if (!Array.isArray(r.languages) || r.languages.length === 0) {
      errors.push(`${at}: list the languages it exercises`);
    }
    if (r.url !== undefined) {
      if (!GITHUB.test(r.url)) errors.push(`${at}: url must be https://github.com/<owner>/<repo>`);
      if (!r.tag) errors.push(`${at}: fetched rows need a tag`);
      if (!pinning && !/^[0-9a-f]{40}$/.test(r.commit ?? '')) {
        errors.push(`${at}: commit is not a 40-hex sha (fix: bin/qa corpus fetch --pin ${r.name})`);
      }
      if (!pinning && !/^[0-9a-f]{64}$/.test(r.sha256 ?? '')) {
        errors.push(`${at}: sha256 is not 64-hex (fix: bin/qa corpus fetch --pin ${r.name})`);
      }
    }
    if (r.local !== undefined && (r.local.startsWith('/') || r.local.startsWith('~'))) {
      errors.push(`${at}: local must be relative to the main checkout (no personal paths)`);
    }
    if (r.subdir !== undefined && (r.subdir.startsWith('/') || r.subdir.includes('..'))) {
      errors.push(`${at}: subdir must be a relative path inside the repo`);
    }
    if (r.nightly && r.url === undefined) errors.push(`${at}: only fetched rows can run nightly`);
    if (r.scip !== undefined) {
      if (r.scip === null || typeof r.scip !== 'object' || Array.isArray(r.scip)) {
        errors.push(`${at}: scip must be an object`);
      } else {
        errors.push(...scipErrors(r.scip).map((e) => `${at}: scip.${e}`));
      }
    }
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

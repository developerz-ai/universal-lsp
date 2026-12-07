/**
 * third_party/manifest.json — the one record of what is vendored, from where, at
 * which pin, under which license. Read by scripts/vendor/sync.ts (fetch),
 * scripts/lint/vendored-licenses.ts (guard) and cmake/Grammars.cmake (build).
 */

export const MANIFEST = 'third_party/manifest.json';

/** Licenses compatible with shipping inside an Apache-2.0 / MIT static binary. */
export const SPDX_ALLOWLIST = [
  'MIT',
  'BSD-2-Clause',
  'BSD-3-Clause',
  'Apache-2.0',
  'BSL-1.0',
  'CC0-1.0',
  'Zlib',
] as const;

/** Upstream license location: a file to copy, or a comment block to cut out of a source. */
export type LicenseSource = string | { extract: string; from: string; to: string };

export interface GrammarLanguage {
  /** Language id the registry answers to, e.g. `tsx`. */
  id: string;
  /** Entry point the generated parser.c exports, e.g. `tree_sitter_tsx`. */
  symbol: string;
  /** Directory holding parser.c (and scanner.c if any), relative to the dependency path. */
  src: string;
  /** Query files concatenated in order, repo-relative. */
  tags: string[];
  highlights: string[];
}

export interface Dependency {
  name: string;
  /** git remote, or a `.tar.gz` / `.tar.bz2` URL for a tarball row. */
  url: string;
  /** git rows: the tag fetched and the commit it must resolve to. */
  tag?: string;
  commit?: string;
  /**
   * git rows, optional: the GitHub snapshot of `commit` (…/archive/<commit>.tar.gz),
   * pinned by `sha256`. Fetched instead of cloning `tag`, so a row can pin a commit
   * no tag names (then `tag` is the branch it sits on).
   */
  archive?: string;
  /** tarball rows: the release version and the archive's sha256. */
  version?: string;
  sha256?: string;
  spdx: string;
  /** Repo-relative directory the kept files land in. */
  path: string;
  license: LicenseSource;
  keep: string[];
  drop?: string[];
  languages?: GrammarLanguage[];
}

export interface Manifest {
  comment?: string;
  dependencies: Dependency[];
}

export const isTarball = (dep: Dependency) => /\.tar\.(gz|bz2)$/.test(dep.url);

/** Pinned means content-addressed: a full commit sha, or a tarball sha256. */
export function pinProblem(dep: Dependency): string | null {
  if (isTarball(dep)) {
    return /^[0-9a-f]{64}$/.test(dep.sha256 ?? '')
      ? null
      : 'tarball row needs a 64-hex `sha256` — a URL alone can be re-uploaded';
  }
  if (!dep.tag) return 'git row needs a `tag` — the human-readable pin';
  if (!/^[0-9a-f]{40}$/.test(dep.commit ?? '')) {
    return 'git row needs a 40-hex `commit` — tags move; run `bun run scripts/vendor/sync.ts --pin <name>`';
  }
  if (dep.archive === undefined) return null;
  if (!dep.archive.endsWith(`/archive/${dep.commit}.tar.gz`)) {
    return `\`archive\` must be the snapshot of commit ${dep.commit} (…/archive/<commit>.tar.gz)`;
  }
  return /^[0-9a-f]{64}$/.test(dep.sha256 ?? '')
    ? null
    : 'row with an `archive` needs its 64-hex `sha256`; run `bun run scripts/vendor/sync.ts --pin <name>`';
}

export async function loadManifest(root: string): Promise<Manifest> {
  const file = Bun.file(`${root}/${MANIFEST}`);
  if (!(await file.exists())) throw new Error(`${MANIFEST} not found under ${root}`);
  const manifest = (await file.json()) as Manifest;
  if (!Array.isArray(manifest.dependencies)) {
    throw new Error(`${MANIFEST}: top-level \`dependencies\` must be an array`);
  }
  return manifest;
}

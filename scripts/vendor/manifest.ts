/**
 * third_party/manifest.json — the one record of what third-party code ships, from
 * where, at which pin, under which license. Nothing it lists is committed: CMake
 * fetches each `archive` at configure time and verifies it against `sha256`
 * (cmake/ThirdParty.cmake). Checked by scripts/lint/vendored-licenses.ts.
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
  // SQLite's public-domain dedication (ADR 0011 amendment): the export command only.
  'blessing',
] as const;

/** License location inside the extracted archive: a file, or a comment block in a source. */
export type LicenseSource = string | { extract: string; from: string; to: string };

export interface GrammarLanguage {
  /** Language id the registry answers to, e.g. `tsx`. */
  id: string;
  /** Entry point the generated parser.c exports, e.g. `tree_sitter_tsx`. */
  symbol: string;
  /** Directory holding parser.c (and scanner.c if any), relative to the archive root. */
  src: string;
  /** Query files concatenated in order: `@<row>/<path>` inside a row's archive, else repo-relative. */
  tags: string[];
}

export interface Dependency {
  name: string;
  /** Upstream home, for humans. */
  url: string;
  /** Tagged-repository rows: the release tag and the commit it resolved to. */
  tag?: string;
  commit?: string;
  /** Release-tarball rows: the upstream version. */
  version?: string;
  /** What CMake downloads. A tagged row's archive is the snapshot of `commit`. */
  archive: string;
  /** sha256 of `archive` — the pin CMake verifies. */
  sha256: string;
  spdx: string;
  license: LicenseSource;
  languages?: GrammarLanguage[];
}

export interface Manifest {
  comment?: string;
  /** Files we wrote under third_party/, e.g. a worked example plugin: not fetched code. */
  authored?: string[];
  dependencies: Dependency[];
}

/** Pinned means content-addressed: the archive's sha256, plus a full commit for tagged rows. */
export function pinProblem(dep: Dependency): string | null {
  if (!/^https:\/\//.test(dep.archive ?? '')) {
    return 'needs an https `archive` URL — what CMake downloads';
  }
  if (!/^[0-9a-f]{64}$/.test(dep.sha256 ?? '')) {
    return (
      'needs a 64-hex `sha256` of `archive` — a URL alone can be re-uploaded. ' +
      'Compute: curl -fsSL <archive> | sha256sum'
    );
  }
  if (dep.tag === undefined) {
    return dep.version
      ? null
      : 'needs a `tag` (tagged repository) or a `version` (release tarball)';
  }
  if (!/^[0-9a-f]{40}$/.test(dep.commit ?? '')) {
    return 'tagged row needs a 40-hex `commit` — tags move';
  }
  return dep.archive.endsWith(`/archive/${dep.commit}.tar.gz`)
    ? null
    : `\`archive\` must be the snapshot of commit ${dep.commit} (…/archive/<commit>.tar.gz)`;
}

/** The archive-relative file CMake checks for; null when it is not a safe relative path. */
export function licensePath(dep: Dependency): string | null {
  const path = typeof dep.license === 'string' ? dep.license : dep.license?.extract;
  if (typeof path !== 'string' || path === '' || path.startsWith('/')) return null;
  return path.split('/').includes('..') ? null : path;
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

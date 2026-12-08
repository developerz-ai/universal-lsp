/**
 * Each product states its version once per file that needs it, and every one of
 * those places agrees with the release-please manifest.
 *
 * WHY THIS IS MECHANICAL: the release PR bumps versions by rewriting the lines
 * that carry an `x-release-please-*` marker in the files its config lists. A
 * version written anywhere else, a marker deleted in a refactor, or a file dropped
 * from the config is not an error to release-please: it bumps what it finds and
 * the release ships a binary that reports the old version. The tag is immutable,
 * so that is found by a user, after the fact.
 *
 * Fix: never edit a version by hand. Merge the release PR; to add a place that
 * states a version, mark its line and list the file in release-please-config.json
 * and in PRODUCTS below. Runbook: docs/engine/releasing.md.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import {
  cmakeProjectVersion,
  GRAPH_LITE_HEADER,
  macroVersion,
  VERSION_HEADER,
} from '../release/version-check.ts';

export const CONFIG = 'release-please-config.json';
export const MANIFEST = '.release-please-manifest.json';

/** An inline marker (CMake) or the opening of a marker pair (the clang-formatted headers). */
const MARKER = /x-release-please-(?:start-)?(?:major|minor|patch|version)\b/g;

/** One place a product's version is written. */
interface VersionFile {
  /** Repo-relative path. */
  path: string;
  /** Lines release-please rewrites in it. */
  markers: number;
  /** Every version the file states; they must all equal the manifest's. */
  read(text: string): string[];
}

interface Product {
  /** The package's key in the manifest and the config: its directory. */
  dir: string;
  files: VersionFile[];
}

/** `set(GRAPH_LITE_VERSION X.Y.Z)` and its three parts, then the standalone `project()`. */
function graphLiteCmakeVersions(text: string): string[] {
  const one = (pattern: RegExp, what: string): string => {
    const value = text.match(pattern)?.[1];
    if (value === undefined) throw new Error(`graph-lite/CMakeLists.txt: no ${what}`);
    return value;
  };
  const part = (name: string) =>
    one(
      new RegExp(`^set\\(GRAPH_LITE_VERSION_${name} (\\d+)\\)`, 'm'),
      `GRAPH_LITE_VERSION_${name}`,
    );
  return [
    one(/project\(graph-lite VERSION (\S+)/, '`project(graph-lite VERSION …)`'),
    one(/^set\(GRAPH_LITE_VERSION (\S+)\)/m, '`set(GRAPH_LITE_VERSION …)`'),
    `${part('MAJOR')}.${part('MINOR')}.${part('PATCH')}`,
  ];
}

export const PRODUCTS: Product[] = [
  {
    dir: '.',
    files: [
      { path: VERSION_HEADER, markers: 4, read: (t) => [macroVersion(t, 'ULSP', VERSION_HEADER)] },
      { path: 'CMakeLists.txt', markers: 1, read: (t) => [cmakeProjectVersion(t)] },
    ],
  },
  {
    dir: 'graph-lite',
    files: [
      {
        path: GRAPH_LITE_HEADER,
        markers: 4,
        read: (t) => [macroVersion(t, 'GRAPH_LITE', GRAPH_LITE_HEADER)],
      },
      { path: 'graph-lite/CMakeLists.txt', markers: 5, read: graphLiteCmakeVersions },
    ],
  },
];

interface ReleaseConfig {
  packages?: Record<string, { 'extra-files'?: unknown[] }>;
}

export const name = 'version-sync';
export const describe = 'each product states one version: manifest, headers and CMake agree';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  const add = (file: string, message: string) =>
    findings.push({ file, line: 1, message: `${message} Guard: scripts/lint/version-sync.ts` });

  const manifest = (await Bun.file(`${root}/${MANIFEST}`).json()) as Record<string, string>;
  const config = (await Bun.file(`${root}/${CONFIG}`).json()) as ReleaseConfig;

  const known = PRODUCTS.map((p) => p.dir).sort();
  for (const [file, keys] of [
    [MANIFEST, Object.keys(manifest)],
    [CONFIG, Object.keys(config.packages ?? {})],
  ] as const) {
    if (keys.sort().join() !== known.join()) {
      add(
        file,
        `lists packages [${keys.join(', ')}] but the products are [${known.join(', ')}] — a product is added in both files and in PRODUCTS.`,
      );
    }
  }

  for (const product of PRODUCTS) {
    const released = manifest[product.dir];
    if (released === undefined) continue; // reported above
    const prefix = product.dir === '.' ? '' : `${product.dir}/`;
    const listed = (config.packages?.[product.dir]?.['extra-files'] ?? []).map(
      (entry) => `${prefix}${entry}`,
    );
    const expected = product.files.map((f) => f.path);
    if ([...listed].sort().join() !== [...expected].sort().join()) {
      add(
        CONFIG,
        `package "${product.dir}" bumps [${listed.join(', ')}] but its version lives in [${expected.join(', ')}] — list exactly those under extra-files, or the release PR leaves one behind.`,
      );
    }

    for (const file of product.files) {
      const text = await Bun.file(`${root}/${file.path}`).text();
      const markers = text.match(MARKER)?.length ?? 0;
      if (markers !== file.markers) {
        add(
          file.path,
          `carries ${markers} x-release-please markers, expected ${file.markers} — every line that states the version carries its marker (CMake: at the end of the line; headers: a start/end pair around it), or the release PR does not bump it.`,
        );
      }
      let versions: string[];
      try {
        versions = file.read(text);
      } catch (error) {
        add(file.path, `${(error as Error).message}.`);
        continue;
      }
      for (const version of versions.filter((v) => v !== released)) {
        add(
          file.path,
          `says ${version} but ${MANIFEST} says "${product.dir}" is ${released} — versions are bumped by merging the release PR, never by hand; revert the edit.`,
        );
      }
    }
  }
  return findings;
}

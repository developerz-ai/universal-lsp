#!/usr/bin/env bun
/**
 * CycloneDX SBOM for a release, generated from third_party/manifest.json — the
 * one record of what is compiled into the static binary. Nothing is discovered
 * by scanning: a dependency the manifest does not name cannot be in the build
 * (scripts/lint/vendored-licenses.ts), so the manifest IS the bill of materials.
 *
 * A pure function of (manifest, version): no timestamp, no random serial number,
 * so the same tag always produces the same bytes and its checksum is stable.
 *
 *   bun run scripts/release/sbom.ts --version 0.1.0 --out dist/ulsp-0.1.0.cdx.json
 */
import { REPO_ROOT } from '../lib/git.ts';
import { type Dependency, loadManifest, pinProblem } from '../vendor/manifest.ts';

export interface SbomComponent {
  type: 'library';
  'bom-ref': string;
  name: string;
  version: string;
  purl: string;
  licenses: Array<{ license: { id: string } }>;
  hashes: Array<{ alg: 'SHA-256'; content: string }>;
  externalReferences: Array<{ type: 'vcs' | 'distribution'; url: string }>;
}

export interface Sbom {
  bomFormat: 'CycloneDX';
  specVersion: '1.5';
  version: 1;
  metadata: {
    component: {
      type: 'application';
      'bom-ref': string;
      name: string;
      version: string;
      licenses: Array<{ license: { id: string } }>;
    };
  };
  components: SbomComponent[];
  dependencies: Array<{ ref: string; dependsOn: string[] }>;
}

/** Package URL: the commit for a tagged row (tags move), the release version for a tarball. */
export function purl(dep: Dependency): string {
  const github = dep.url.match(/^https:\/\/github\.com\/([^/]+)\/([^/]+?)(?:\.git)?$/);
  if (github && dep.commit) return `pkg:github/${github[1]}/${github[2]}@${dep.commit}`;
  return `pkg:generic/${dep.name}@${dep.version ?? dep.tag}?download_url=${encodeURIComponent(dep.archive)}`;
}

/** Every row carries the sha256 of the archive the build compiled: the SBOM's hash. */
function component(dep: Dependency): SbomComponent {
  const problem = pinProblem(dep);
  if (problem) throw new Error(`third_party/manifest.json: ${dep.name}: ${problem}`);
  const tagged = dep.tag !== undefined;
  return {
    type: 'library',
    'bom-ref': purl(dep),
    name: dep.name,
    version: (tagged ? dep.tag : dep.version) as string,
    purl: purl(dep),
    licenses: [{ license: { id: dep.spdx } }],
    hashes: [{ alg: 'SHA-256', content: dep.sha256 }],
    externalReferences: [
      ...(tagged ? [{ type: 'vcs' as const, url: dep.url }] : []),
      { type: 'distribution', url: dep.archive },
    ],
  };
}

export function buildSbom(dependencies: Dependency[], version: string): Sbom {
  if (!/^\d+\.\d+\.\d+$/.test(version)) {
    throw new Error(`sbom: version '${version}' is not X.Y.Z — pass the engine version, not a tag`);
  }
  const root = `pkg:github/developerz-ai/universal-lsp@v${version}`;
  const components = dependencies.map(component);
  return {
    bomFormat: 'CycloneDX',
    specVersion: '1.5',
    version: 1,
    metadata: {
      component: {
        type: 'application',
        'bom-ref': root,
        name: 'ulsp',
        version,
        licenses: [{ license: { id: 'Apache-2.0' } }],
      },
    },
    components,
    dependencies: [{ ref: root, dependsOn: components.map((c) => c['bom-ref']) }],
  };
}

if (import.meta.main) {
  const arg = (flag: string): string => {
    const at = process.argv.indexOf(flag);
    const value = at === -1 ? undefined : process.argv[at + 1];
    if (!value) throw new Error(`sbom: ${flag} <value> is required`);
    return value;
  };
  const manifest = await loadManifest(REPO_ROOT);
  const sbom = buildSbom(manifest.dependencies, arg('--version'));
  await Bun.write(arg('--out'), `${JSON.stringify(sbom, null, 2)}\n`);
  console.log(`sbom: ${sbom.components.length} components -> ${arg('--out')}`);
}

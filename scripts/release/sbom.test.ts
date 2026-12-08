import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import { type Dependency, loadManifest } from '../vendor/manifest.ts';
import { buildSbom, purl } from './sbom.ts';

const git: Dependency = {
  name: 'yyjson',
  url: 'https://github.com/ibireme/yyjson',
  tag: '0.13.0',
  commit: '6447536015f3d600f3d65323b10976103b337ca7',
  archive:
    'https://github.com/ibireme/yyjson/archive/6447536015f3d600f3d65323b10976103b337ca7.tar.gz',
  sha256: '13d53411c9d818836a2dc0b3f4be40c34ee4e0fcd21ff903e0aebbfd52e9e08d',
  spdx: 'MIT',
  license: 'LICENSE',
};
const tarball: Dependency = {
  name: 'lua',
  url: 'https://www.lua.org',
  version: '5.4.9',
  archive: 'https://www.lua.org/ftp/lua-5.4.9.tar.gz',
  sha256: '2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6',
  spdx: 'MIT',
  license: 'LICENSE',
};

describe('release SBOM', () => {
  it('identifies a git dependency by its commit, not its movable tag', () => {
    expect(purl(git)).toBe('pkg:github/ibireme/yyjson@6447536015f3d600f3d65323b10976103b337ca7');
    const [component] = buildSbom([git], '1.2.3').components;
    expect(component?.version).toBe('0.13.0');
    expect(component?.licenses).toEqual([{ license: { id: 'MIT' } }]);
    expect(component?.externalReferences).toEqual([
      { type: 'vcs', url: git.url },
      { type: 'distribution', url: git.archive },
    ]);
    expect(component?.hashes).toEqual([{ alg: 'SHA-256', content: git.sha256 }]);
  });

  it('carries the archive checksum for a tarball dependency', () => {
    const [component] = buildSbom([tarball], '1.2.3').components;
    expect(component?.purl).toBe(
      'pkg:generic/lua@5.4.9?download_url=https%3A%2F%2Fwww.lua.org%2Fftp%2Flua-5.4.9.tar.gz',
    );
    expect(component?.version).toBe('5.4.9');
    expect(component?.hashes).toEqual([{ alg: 'SHA-256', content: tarball.sha256 }]);
    expect(component?.externalReferences).toEqual([{ type: 'distribution', url: tarball.archive }]);
  });

  it('describes ulsp at the released version and links every component to it', () => {
    const sbom = buildSbom([git, tarball], '1.2.3');
    expect(sbom.bomFormat).toBe('CycloneDX');
    expect(sbom.specVersion).toBe('1.5');
    expect(sbom.metadata.component).toMatchObject({ name: 'ulsp', version: '1.2.3' });
    expect(sbom.dependencies).toEqual([
      { ref: sbom.metadata.component['bom-ref'], dependsOn: [purl(git), purl(tarball)] },
    ]);
  });

  it('is a pure function of its inputs, so a tag always yields the same bytes', () => {
    expect(JSON.stringify(buildSbom([git], '1.2.3'))).toBe(
      JSON.stringify(buildSbom([git], '1.2.3')),
    );
  });

  it('refuses a tag where a version belongs, and an unpinned row', () => {
    expect(() => buildSbom([git], 'v1.2.3')).toThrow(/not X\.Y\.Z/);
    expect(() => buildSbom([{ ...git, commit: undefined }], '1.2.3')).toThrow(/yyjson.*commit/);
  });

  it('covers every row of the real manifest with a unique reference', async () => {
    const { dependencies } = await loadManifest(REPO_ROOT);
    const sbom = buildSbom(dependencies, '0.0.1');
    expect(sbom.components.map((c) => c.name)).toEqual(dependencies.map((d) => d.name));
    expect(new Set(sbom.components.map((c) => c['bom-ref'])).size).toBe(dependencies.length);
  });
});

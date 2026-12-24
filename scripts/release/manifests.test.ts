import { afterAll, describe, expect, it } from 'bun:test';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { parseSums, render, renderManifests } from './manifests.ts';
import { TARGETS } from './package.ts';

const work = mkdtempSync(join(tmpdir(), 'ulsp-manifests-'));
afterAll(() => rmSync(work, { recursive: true, force: true }));

const ASSETS = [...TARGETS.map((t) => `ulsp-${t}.tar.gz`), 'ulsp-windows-x64.zip'];
const hashOf = (asset: string) => new Bun.CryptoHasher('sha256').update(asset).digest('hex');
const SUMS = ASSETS.map((a) => `${hashOf(a)}  ${a}`).join('\n');

describe('release manifests', () => {
  it('renders every template with the version and each asset sum', async () => {
    const sums = join(work, 'SHA256SUMS');
    writeFileSync(sums, `${SUMS}\n`);
    const out = join(work, 'out');
    const written = await renderManifests({ version: '1.2.3', sums, out });
    expect(written.map((p) => p.slice(out.length + 1)).sort()).toEqual([
      'homebrew/ulsp.rb',
      'mcp/server.json',
      'scoop/ulsp.json',
      'winget/DeveloperzAI.ulsp.installer.yaml',
      'winget/DeveloperzAI.ulsp.locale.en-US.yaml',
      'winget/DeveloperzAI.ulsp.yaml',
    ]);

    const formula = await Bun.file(join(out, 'homebrew/ulsp.rb')).text();
    expect(formula).toContain('version "1.2.3"');
    for (const t of ['darwin-arm64', 'darwin-x64', 'linux-arm64', 'linux-x64']) {
      const asset = `ulsp-${t}.tar.gz`;
      expect(formula).toContain(
        `releases/download/v1.2.3/${asset}"\n      sha256 "${hashOf(asset)}"`,
      );
    }
    expect(formula).toContain('bin.install "bin/ulsp"');

    const scoop = await Bun.file(join(out, 'scoop/ulsp.json')).json();
    expect(scoop.version).toBe('1.2.3');
    expect(scoop.architecture['64bit']).toEqual({
      url: 'https://github.com/developerz-ai/universal-lsp/releases/download/v1.2.3/ulsp-windows-x64.zip',
      hash: hashOf('ulsp-windows-x64.zip'),
      extract_dir: 'ulsp-windows-x64',
    });

    // The MCP registry takes a version only when the npm package names the same server.
    const mcp = await Bun.file(join(out, 'mcp/server.json')).json();
    const npm = await Bun.file(join(REPO_ROOT, 'packages/npm/ulsp/package.json')).json();
    expect(mcp.name).toBe(npm.mcpName);
    expect(mcp.description.length).toBeLessThanOrEqual(100);
    expect(mcp.version).toBe('1.2.3');
    expect(mcp.packages).toMatchObject([
      { registryType: 'npm', identifier: npm.name, version: '1.2.3' },
    ]);

    const installer = Bun.YAML.parse(
      await Bun.file(join(out, 'winget/DeveloperzAI.ulsp.installer.yaml')).text(),
    ) as { PackageVersion: string; Installers: Array<Record<string, string>> };
    expect(String(installer.PackageVersion)).toBe('1.2.3');
    expect(installer.Installers[0]?.InstallerSha256).toBe(hashOf('ulsp-windows-x64.zip'));
  });

  it('fails on a missing sum, naming the template and the asset', async () => {
    const sums = join(work, 'SHA256SUMS.short');
    writeFileSync(
      sums,
      SUMS.split('\n')
        .filter((l) => !l.endsWith('.zip'))
        .join('\n'),
    );
    await expect(
      renderManifests({ version: '1.2.3', sums, out: join(work, 'bad') }),
    ).rejects.toThrow(
      /packaging\/scoop\/ulsp\.json\.tmpl needs the sha256 of ulsp-windows-x64\.zip/,
    );
  });

  it('fails on an unreplaced placeholder', async () => {
    expect(() => render('t.tmpl', 'v{{version}} {{sha}}', '1.0.0', new Map())).toThrow(
      /t\.tmpl has an unknown placeholder \{\{sha\}\}/,
    );
    const fx = await fixture({
      'packaging/homebrew/ulsp.rb.tmpl': '{{version}} {{url}}',
      'packaging/scoop/ulsp.json.tmpl': '{}',
      'packaging/winget/a.yaml.tmpl': 'a: 1',
      'packaging/mcp/server.json.tmpl': '{}',
      SHA256SUMS: '',
    });
    try {
      await expect(
        renderManifests({
          version: '1.0.0',
          sums: join(fx.root, 'SHA256SUMS'),
          out: join(fx.root, 'o'),
          root: fx.root,
        }),
      ).rejects.toThrow(/unknown placeholder \{\{url\}\}/);
    } finally {
      fx.dispose();
    }
  });

  it('refuses a malformed SHA256SUMS line or a v-prefixed version', async () => {
    expect(() => parseSums('abc  file\n')).toThrow(/line 1 is not/);
    expect(parseSums(`${'a'.repeat(64)} *bin.zip\n`).get('bin.zip')).toBe('a'.repeat(64));
    await expect(
      renderManifests({ version: 'v1.2.3', sums: join(work, 'SHA256SUMS'), out: join(work, 'v') }),
    ).rejects.toThrow(/not X\.Y\.Z/);
  });
});

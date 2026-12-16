import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { type Dependency, loadManifest, MANIFEST as VENDOR_MANIFEST } from '../vendor/manifest.ts';
import { run } from './vendored-licenses.ts';

const COMMIT = 'a'.repeat(40);
const SHA256 = 'b'.repeat(64);

function row(over: Partial<Dependency> = {}): Dependency {
  return {
    name: 'demo',
    url: 'https://example.invalid/demo',
    tag: 'v1.0.0',
    commit: COMMIT,
    archive: `https://example.invalid/demo/archive/${COMMIT}.tar.gz`,
    sha256: SHA256,
    spdx: 'MIT',
    license: 'LICENSE',
    ...over,
  };
}

const MANIFEST = 'third_party/manifest.json';

async function check(
  rows: Dependency[],
  files: Record<string, string> = {},
  tracked = [MANIFEST],
  authored?: string[],
) {
  const fx = await fixture({
    [MANIFEST]: JSON.stringify({ dependencies: rows, authored }),
    ...files,
  });
  try {
    return await run(fx.root, tracked);
  } finally {
    fx.dispose();
  }
}

const grammar = (tags: string[]): Dependency =>
  row({
    name: 'grammar-x',
    languages: [{ id: 'x', symbol: 'tree_sitter_x', src: 'src', tags }],
  });

describe('vendored-licenses', () => {
  it('passes a pinned, licensed, allowlisted row', async () => {
    expect(await check([row()])).toEqual([]);
  });

  it('passes a release-tarball row pinned by version + sha256', async () => {
    const tarball = row({
      tag: undefined,
      commit: undefined,
      version: '1.0',
      archive: 'https://example.invalid/demo-1.0.tar.gz',
    });
    expect(await check([tarball])).toEqual([]);
  });

  it('flags an SPDX id outside the allowlist', async () => {
    const findings = await check([row({ spdx: 'GPL-3.0-only' })]);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('GPL-3.0-only');
  });

  it('flags a row without a sha256', async () => {
    const findings = await check([row({ sha256: '' })]);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('sha256');
  });

  it('flags a tagged row without a full commit', async () => {
    const findings = await check([row({ commit: 'abc123' })]);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('40-hex');
  });

  it('flags an archive that is not the pinned commit', async () => {
    const findings = await check([
      row({ archive: 'https://example.invalid/demo/archive/v1.0.0.tar.gz' }),
    ]);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('snapshot of commit');
  });

  it('flags a non-https archive', async () => {
    const findings = await check([row({ archive: `http://example.invalid/${COMMIT}.tar.gz` })]);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('https');
  });

  it('flags a license path that escapes the archive', async () => {
    for (const license of ['../LICENSE', '/LICENSE', '']) {
      const findings = await check([row({ license })]);
      expect(findings).toHaveLength(1);
      expect(findings[0]?.message).toContain('`license`');
    }
  });

  it('accepts a license extracted from a source comment', async () => {
    const license = { extract: 'src/demo.h', from: 'Copyright', to: 'SOFTWARE.' };
    expect(await check([row({ license })])).toEqual([]);
  });

  it('flags a duplicated row name', async () => {
    const findings = await check([row(), row()]);
    expect(findings.map((f) => f.message).some((m) => m.includes('listed twice'))).toBe(true);
  });

  it('resolves @row query paths against the manifest', async () => {
    expect(await check([grammar(['@grammar-x/queries/tags.scm'])])).toEqual([]);
    const findings = await check([grammar(['@nope/queries/tags.scm'])]);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('"nope"');
  });

  it('requires repo-relative query paths to exist', async () => {
    const authored = 'analysis/queries/x/tags.scm';
    expect(await check([grammar([authored])], { [authored]: '(x) @y\n' })).toEqual([]);
    const findings = await check([grammar([authored])]);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('does not exist');
  });

  it('flags committed third-party files, but not the manifest', async () => {
    const findings = await check([row()], {}, [MANIFEST, 'third_party/demo/demo.h']);
    expect(findings.map((f) => f.file)).toEqual(['third_party/demo/demo.h']);
  });

  it('accepts authored example files declared in the manifest', async () => {
    const authored = 'third_party/example_plugin/plugin.lua';
    const files = { [authored]: 'return {}\n' };
    expect(await check([row()], files, [MANIFEST, authored], [authored])).toEqual([]);
    // An undeclared file is still fetched code with no pin: the guard must not
    // quietly learn to allow every file under third_party/.
    const findings = await check([row()], files, [MANIFEST, authored]);
    expect(findings.map((f) => f.file)).toEqual([authored]);
  });

  it('rejects authored entries that are missing or outside third_party/', async () => {
    const missing = await check([row()], {}, [MANIFEST], ['third_party/nowhere/x.lua']);
    expect(missing).toHaveLength(1);
    expect(missing[0]?.message).toContain('does not exist');

    const outside = await check(
      [row()],
      { 'plugin.lua': 'return {}\n' },
      [MANIFEST],
      ['plugin.lua'],
    );
    expect(outside).toHaveLength(1);
    expect(outside[0]?.message).toContain('inside third_party/');

    const malformed = await check([row()], {}, [MANIFEST], [123 as unknown as string]);
    expect(malformed[0]?.message).toContain('list of repo-relative file paths');
  });

  it('declares the real example plugin as authored, not vendored', async () => {
    const manifest = await loadManifest(REPO_ROOT);
    expect(manifest.authored).toContain('third_party/example_plugin/plugin.lua');
    expect(manifest.dependencies.some((d) => d.name === 'example_plugin')).toBe(false);
    expect(VENDOR_MANIFEST).toBe(MANIFEST);
  });

  it('passes the real tree, which pins something', async () => {
    expect((await loadManifest(REPO_ROOT)).dependencies.length).toBeGreaterThan(0);
    expect(await run()).toEqual([]);
  });
});

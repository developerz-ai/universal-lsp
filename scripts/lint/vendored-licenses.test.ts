import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { type Dependency, loadManifest } from '../vendor/manifest.ts';
import { run } from './vendored-licenses.ts';

const SHA = 'a'.repeat(40);

function row(over: Partial<Dependency> = {}): Dependency {
  return {
    name: 'demo',
    url: 'https://example.invalid/demo',
    tag: 'v1.0.0',
    commit: SHA,
    spdx: 'MIT',
    path: 'third_party/demo',
    license: 'LICENSE',
    keep: ['demo.h'],
    ...over,
  };
}

async function check(rows: Dependency[], files: Record<string, string>) {
  const fx = await fixture({
    'third_party/manifest.json': JSON.stringify({ dependencies: rows }),
    ...files,
  });
  try {
    return await run(fx.root);
  } finally {
    fx.dispose();
  }
}

const VENDORED = { 'third_party/demo/demo.h': '', 'third_party/demo/LICENSE': 'MIT text' };

describe('vendored-licenses', () => {
  it('passes a pinned, licensed, allowlisted row', async () => {
    expect(await check([row()], VENDORED)).toEqual([]);
  });

  it('flags a missing LICENSE file', async () => {
    const findings = await check([row()], { 'third_party/demo/demo.h': '' });
    expect(findings).toHaveLength(1);
    expect(findings[0]?.file).toBe('third_party/demo/LICENSE');
  });

  it('flags an SPDX id outside the allowlist', async () => {
    const findings = await check([row({ spdx: 'GPL-3.0-only' })], VENDORED);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('GPL-3.0-only');
  });

  it('flags a git row without a full commit', async () => {
    const findings = await check([row({ commit: '' })], VENDORED);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('unpinned');
  });

  it('flags a tarball row without a sha256', async () => {
    const tarball = row({ url: 'https://example.invalid/demo-1.0.tar.gz', tag: undefined });
    const findings = await check([tarball], VENDORED);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('sha256');
  });

  it('flags an archive that is not the snapshot of the pinned commit, or has no sha256', async () => {
    const archive = `https://example.invalid/demo/archive/${SHA}.tar.gz`;
    expect(await check([row({ archive, sha256: 'b'.repeat(64) })], VENDORED)).toEqual([]);

    const moved = await check(
      [row({ archive: archive.replace(SHA, 'c'.repeat(40)), sha256: 'b'.repeat(64) })],
      VENDORED,
    );
    expect(moved).toHaveLength(1);
    expect(moved[0]?.message).toContain('snapshot of commit');

    const unhashed = await check([row({ archive })], VENDORED);
    expect(unhashed).toHaveLength(1);
    expect(unhashed[0]?.message).toContain('sha256');
  });

  it('flags a vendored directory with no manifest row', async () => {
    const findings = await check([row()], { ...VENDORED, 'third_party/stray/x.h': '' });
    expect(findings.map((f) => f.file)).toEqual(['third_party/stray']);
  });

  it('treats third_party/grammars children as rows, not the group itself', async () => {
    const grammar = row({ name: 'grammar-x', path: 'third_party/grammars/x' });
    const files = {
      ...VENDORED,
      'third_party/grammars/x/src/parser.c': '',
      'third_party/grammars/x/LICENSE': 'MIT text',
      'third_party/grammars/y/src/parser.c': '',
    };
    const findings = await check([row(), grammar], files);
    expect(findings.map((f) => f.file)).toEqual(['third_party/grammars/y']);
  });

  it('passes the real tree, which vendors something', async () => {
    expect((await loadManifest(REPO_ROOT)).dependencies.length).toBeGreaterThan(0);
    expect(await run()).toEqual([]);
  });
});

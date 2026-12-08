import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { CONFIG, MANIFEST, PRODUCTS, run } from './version-sync.ts';

/** The real tree's version files, config and manifest: the fixture every case mutates. */
async function tree(): Promise<Record<string, string>> {
  const files: Record<string, string> = {};
  for (const path of [CONFIG, MANIFEST, ...PRODUCTS.flatMap((p) => p.files.map((f) => f.path))]) {
    files[path] = await Bun.file(`${REPO_ROOT}/${path}`).text();
  }
  return files;
}

async function messages(change: (files: Record<string, string>) => void): Promise<string[]> {
  const files = await tree();
  change(files);
  const fx = await fixture(files);
  const findings = await run(fx.root);
  fx.dispose();
  return findings.map((f) => `${f.file}: ${f.message}`);
}

const edit =
  (path: string, from: string | RegExp, to: string) => (files: Record<string, string>) => {
    const before = files[path] as string;
    files[path] = before.replace(from, to);
    expect(files[path]).not.toBe(before);
  };

describe('version-sync', () => {
  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });

  it('flags a version edited by hand, in each file that states one', async () => {
    for (const [path, from, to] of [
      [
        'engine/include/engine/version.h',
        /ULSP_VERSION_STRING "[^"]+"/,
        'ULSP_VERSION_STRING "9.9.9"',
      ],
      ['CMakeLists.txt', /VERSION \d+\.\d+\.\d+ #/, 'VERSION 9.9.9 #'],
      ['graph-lite/include/graph-lite.h', /VERSION_MINOR \d+/, 'VERSION_MINOR 99'],
      [
        'graph-lite/CMakeLists.txt',
        /set\(GRAPH_LITE_VERSION_PATCH \d+\)/,
        'set(GRAPH_LITE_VERSION_PATCH 99)',
      ],
      [
        'graph-lite/CMakeLists.txt',
        /set\(GRAPH_LITE_VERSION \S+\)/,
        'set(GRAPH_LITE_VERSION 9.9.9)',
      ],
      [
        'graph-lite/CMakeLists.txt',
        /project\(graph-lite VERSION \S+/,
        'project(graph-lite VERSION 9.9.9',
      ],
    ] as const) {
      const found = await messages(edit(path, from, to));
      expect(found.length).toBeGreaterThan(0);
      expect(found[0]).toStartWith(`${path}: `);
    }
  });

  it('flags a manifest that moved without the files', async () => {
    const found = await messages((files) => {
      files[MANIFEST] = JSON.stringify({ '.': '9.9.9', 'graph-lite': '9.9.9' });
    });
    expect(found.map((m) => m.split(':')[0]).sort()).toEqual([
      'CMakeLists.txt',
      'engine/include/engine/version.h',
      'graph-lite/CMakeLists.txt',
      'graph-lite/CMakeLists.txt',
      'graph-lite/CMakeLists.txt',
      'graph-lite/include/graph-lite.h',
    ]);
    expect(found[0]).toContain('never by hand');
  });

  it('flags a version line that lost its marker: the release PR would skip it', async () => {
    const found = await messages(
      edit('engine/include/engine/version.h', '// x-release-please-start-patch\n', ''),
    );
    expect(found).toHaveLength(1);
    expect(found[0]).toContain('carries 3 x-release-please markers, expected 4');
  });

  it('flags a version file the release PR is not told to bump', async () => {
    const found = await messages(edit(CONFIG, '"include/graph-lite.h", ', ''));
    expect(found).toHaveLength(1);
    expect(found[0]).toContain('package "graph-lite" bumps [graph-lite/CMakeLists.txt]');
  });

  it('flags a package that exists in one of the two files only', async () => {
    const found = await messages((files) => {
      files[MANIFEST] = JSON.stringify({ '.': JSON.parse(files[MANIFEST] as string)['.'] });
    });
    expect(found).toHaveLength(1);
    expect(found[0]).toContain('lists packages [.] but the products are [., graph-lite]');
  });
});

import { describe, expect, it } from 'bun:test';
import { readdirSync } from 'node:fs';

import { byVersion, changesOf, INDEX, listed, type Written } from './changelog.ts';
import { REPO_ROOT } from './git.ts';

const ENTRY =
  '## [1.8.0](https://github.com/a/b/compare/v1.7.0...v1.8.0) (2027-02-03)\n\n\n### Features\n\n* it [opens](x) ## files\n';
const updates = (entry: string): Written[] => [
  {
    path: INDEX,
    createIfMissing: true,
    updater: { updateContent: (old) => `# Changelog\n\n${entry}\n${old}` },
  },
  { path: 'v.h', createIfMissing: false, updater: { updateContent: () => '1.8.0' } },
];

describe('the changelog', () => {
  it('has a file for each version, word for word, and a line for it in the index', () => {
    const made = byVersion(updates(ENTRY));
    expect(made.map(({ path, createIfMissing }) => [path, createIfMissing])).toEqual([
      ['docs/changelog/1.8.0.md', true],
      ['CHANGELOG.md', false],
      ['v.h', false],
    ]);
    expect(made[0]?.updater.updateContent(undefined)).toBe(ENTRY);
    expect(made[1]?.updater.updateContent('# C\n\nText.\n\n- [1.7.0](a) (b)\n')).toBe(
      '# C\n\nText.\n\n- [1.8.0](docs/changelog/1.8.0.md) (2027-02-03)\n- [1.7.0](a) (b)\n',
    );
  });

  it('knows a first release and a prerelease, and refuses what has no version', () => {
    const path = (head: string) => byVersion(updates(`${head}\n\n* a\n`))[0]?.path;
    expect(path('## 1.0.0 (2027-02-03)')).toBe(changesOf('1.0.0'));
    expect(path('## [2.0.0-rc.1](x) (2027-02-03)')).toBe(changesOf('2.0.0-rc.1'));
    expect(() => path('## Unreleased')).toThrow('no "## X.Y.Z (date)"');
    expect(() => listed('# Changelog\n', '1.0.0', '2027-02-03')).toThrow('lists no version');
  });

  it('leaves a changelog that is not the index of ulsp as release-please has it', () => {
    const [lib] = updates(ENTRY).map((one) => ({ ...one, path: 'graph-lite/CHANGELOG.md' }));
    expect(byVersion([lib as Written])).toEqual([lib as Written]);
  });

  it('is complete: each file is in the index, and the index leads nowhere else', async () => {
    const index = await Bun.file(`${REPO_ROOT}/${INDEX}`).text();
    const linked = [...index.matchAll(/^- \[([^\]]+)\]\(([^)]+)\)/gm)];
    for (const [, version, path] of linked) expect(path).toBe(changesOf(version as string));
    const files = readdirSync(`${REPO_ROOT}/docs/changelog`).map(
      (name) => `docs/changelog/${name}`,
    );
    expect(linked.map(([, , path]) => path as string).sort()).toEqual(files.sort());
    const { '.': now } = await Bun.file(`${REPO_ROOT}/.release-please-manifest.json`).json();
    expect(linked[0]?.[1]).toBe(now);
  });
});

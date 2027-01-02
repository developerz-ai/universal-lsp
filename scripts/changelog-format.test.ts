// release-please writes each component's CHANGELOG.md in its own markdown style
// (`*` bullets). Biome reformatting it would fail every release PR's "Format +
// guards" lane, so each generated changelog must be outside Biome's file set.
import { expect, test } from 'bun:test';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

import { changesOf } from './lib/changelog.ts';

const ROOT = join(import.meta.dir, '..');
const read = (path: string) => JSON.parse(readFileSync(join(ROOT, path), 'utf8'));

test('every release-please changelog is excluded from Biome', () => {
  const packages: Record<string, unknown> = read('release-please-config.json').packages;
  const includes: string[] = read('biome.json').files.includes;
  const changelogs = Object.keys(packages).map((dir) =>
    dir === '.' ? 'CHANGELOG.md' : `${dir}/CHANGELOG.md`,
  );
  expect(changelogs.length).toBeGreaterThan(0);
  for (const changelog of [...changelogs, dirname(changesOf('1.0.0'))])
    expect(includes).toContain(`!${changelog}`);
});

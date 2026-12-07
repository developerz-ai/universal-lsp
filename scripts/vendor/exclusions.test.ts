import { describe, expect, it } from 'bun:test';
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';

/**
 * Third-party code is checked by vendored-licenses.ts and nothing else: our
 * formatter, linters and analyzers must never scan it. It is fetched, not
 * committed, but lands in-tree whenever CPM_SOURCE_CACHE points under
 * third_party/. One of them picking up third_party/ means a 10 MB generated parser.c "fails formatting", or clang-tidy
 * reports a thousand Asio headers, and someone reaches for a suppression. Each
 * exclusion lives in another tool's config, so pin them all here.
 */
const VENDORED_SAMPLES = [
  'third_party/grammars/c/src/parser.c',
  'third_party/asio/include/asio.hpp',
];

const text = (rel: string) => Bun.file(`${REPO_ROOT}/${rel}`).text();

describe('third_party/ exclusions', () => {
  it('clang-format (scripts/format.ts) never globs a vendored file', async () => {
    const sources = (await text('scripts/format.ts')).match(/const SOURCES = '([^']+)'/)?.[1];
    expect(sources).toBeDefined();
    const glob = new Glob(sources as string);
    expect(glob.match('engine/src/version.cpp')).toBe(true);
    expect(VENDORED_SAMPLES.filter((f) => glob.match(f))).toEqual([]);
  });

  it('biome ignores third_party/', async () => {
    const biome = JSON.parse(await text('biome.json')) as { files: { includes: string[] } };
    expect(biome.files.includes).toContain('!**/third_party');
  });

  it('CI clang-tidy drops third_party/ from its file list', async () => {
    const ci = await text('.github/workflows/ci.yml');
    const listing = ci.split('\n').find((l) => l.includes("git ls-files '*.cpp'"));
    expect(listing).toContain("-e 'third_party/'");
  });
});

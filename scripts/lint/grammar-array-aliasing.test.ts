import { describe, expect, it } from 'bun:test';
import { join } from 'node:path';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { cpmCaches, run, unfetchedGrammars } from './grammar-array-aliasing.ts';

const OLD = '#define array_push(self, el) _array__grow((Array *)(self), 1, sizeof(el))\n';
const FIXED = '#define array_push(self, el) _array__grow((void **)&(self)->contents, 1)\n';
const GENEX = '$<$<NOT:$<C_COMPILER_ID:MSVC>>:-fno-strict-aliasing>';
const SHA = 'a'.repeat(64);
/** Where cmake/ThirdParty.cmake extracts the row below: <cache>/<lower name>/<sha256>. */
const ARCHIVE = `cache/grammar-demo/${SHA}`;

const MANIFEST = JSON.stringify({
  dependencies: [
    { name: 'tree-sitter', archive: 'https://x/ts.tar.gz', sha256: 'b'.repeat(64), license: 'L' },
    {
      name: 'grammar-demo',
      archive: 'https://x/demo.tar.gz',
      sha256: SHA,
      license: 'LICENSE',
      languages: [{ id: 'demo', symbol: 'tree_sitter_demo', src: 'src', tags: [] }],
    },
  ],
});

function cmake(parser: string, scanner: string): string {
  return [
    '# a comment naming -fno-strict-aliasing is not the flag',
    `target_compile_options(ts_grammar_\${id} PRIVATE -O2 ${parser})`,
    `target_compile_options(ts_grammar_\${id}_scanner PRIVATE\n    ${scanner})`,
    '',
  ].join('\n');
}

/** `arrayH`: the fetched header (null: none); `fetchedArchive`: false leaves the cache empty. */
async function check(arrayH: string | null, cmakeText: string, fetchedArchive = true) {
  const fx = await fixture({
    'cmake/Grammars.cmake': cmakeText,
    'third_party/manifest.json': MANIFEST,
    ...(fetchedArchive ? { [`${ARCHIVE}/LICENSE`]: 'MIT', [`${ARCHIVE}/src/parser.c`]: '' } : {}),
    ...(fetchedArchive && arrayH !== null
      ? { [`${ARCHIVE}/src/tree_sitter/array.h`]: arrayH }
      : {}),
  });
  try {
    return await run(fx.root, { HOME: fx.root, CPM_SOURCE_CACHE: join(fx.root, 'cache') });
  } finally {
    fx.dispose();
  }
}

describe('grammar-array-aliasing', () => {
  it('passes an old array.h when both targets carry the flag', async () => {
    expect(await check(OLD, cmake(GENEX, GENEX))).toEqual([]);
  });

  it('flags the scanner target when only the parser carries the flag', async () => {
    const findings = await check(OLD, cmake(GENEX, ''));
    expect(findings).toHaveLength(1);
    expect(findings[0]?.file).toBe('cmake/Grammars.cmake');
    expect(findings[0]?.message).toContain(`ts_grammar_\${id}_scanner`);
    expect(findings[0]?.message).toContain('@grammar-demo/src/tree_sitter/array.h');
  });

  it('flags the parser target when only the scanner carries the flag', async () => {
    const findings = await check(OLD, cmake('', GENEX));
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain(`target_compile_options(ts_grammar_\${id} …)`);
  });

  it('flags both targets when the flag is gone', async () => {
    expect(await check(OLD, cmake('', ''))).toHaveLength(2);
  });

  it('needs no flag once every array.h is the fixed one', async () => {
    expect(await check(FIXED, cmake('', ''))).toEqual([]);
    expect(await check(null, cmake('', ''))).toEqual([]);
  });

  it('fails closed when a grammar archive is not fetched, even with the flag present', async () => {
    const findings = await check(OLD, cmake(GENEX, GENEX), false);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.file).toBe('third_party/manifest.json');
    expect(findings[0]?.message).toContain("grammar row 'grammar-demo'");
    expect(findings[0]?.message).toContain('bin/dev deps');
  });

  it('reads the cache a configured build tree recorded, before the default', async () => {
    const fx = await fixture({
      'build/dev/CMakeCache.txt': 'X:BOOL=ON\nCPM_SOURCE_CACHE:PATH=/elsewhere/CPM\n',
    });
    try {
      expect(cpmCaches(fx.root, { HOME: '/h' })).toEqual(['/elsewhere/CPM', '/h/.cache/CPM']);
      expect(cpmCaches(fx.root, { HOME: '/h', CPM_SOURCE_CACHE: '~/c' })).toEqual([
        '/elsewhere/CPM',
        '/h/c',
      ]);
      expect(cpmCaches(fx.root, { HOME: '/h', XDG_CACHE_HOME: '/x' })).toEqual([
        '/elsewhere/CPM',
        '/x/CPM',
      ]);
    } finally {
      fx.dispose();
    }
  });

  it('reports an empty cache once, not once per grammar', async () => {
    const manifest = await Bun.file(`${REPO_ROOT}/third_party/manifest.json`).text();
    const fx = await fixture({ 'third_party/manifest.json': manifest });
    try {
      const env = { CPM_SOURCE_CACHE: `${fx.root}/empty` };
      const missing = await unfetchedGrammars(fx.root, env);
      expect(missing.length).toBeGreaterThan(40);
      const findings = await run(fx.root, env);
      expect(findings).toHaveLength(1);
      expect(findings[0]?.message).toContain(`and ${missing.length - 1} more are not fetched`);
    } finally {
      fx.dispose();
    }
  });

  it('passes on this repository', async () => {
    expect(await run(REPO_ROOT)).toEqual([]);
  });
});

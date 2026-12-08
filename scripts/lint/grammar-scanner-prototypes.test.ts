import { describe, expect, it } from 'bun:test';
import { mkdirSync } from 'node:fs';
import { join } from 'node:path';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { cpmCaches, detect, run, scannerArchives } from './grammar-scanner-prototypes.ts';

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
      languages: [{ id: 'demo', symbol: 'tree_sitter_demo', src: 'src', tags: [], highlights: [] }],
    },
  ],
});

const UNPROTOTYPED = [
  '#include "tree_sitter/parser.h"',
  'void *tree_sitter_demo_external_scanner_create() {',
  '  return NULL;',
  '}',
  'bool tree_sitter_demo_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid) {',
  '  return false;',
  '}',
  '',
].join('\n');

const PROTOTYPED = UNPROTOTYPED.replace(
  'tree_sitter_demo_external_scanner_create() {',
  'tree_sitter_demo_external_scanner_create(void) {',
);

const GRAMMARS_WIRED = [
  'function(_ulsp_add_grammar id src_dir symbol)',
  '    ulsp_scanner_prototype_header(${id} "${symbol}" _proto_header)',
  '    target_compile_options(ts_grammar_${id}_scanner PRIVATE',
  '        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-include;${_proto_header}>)',
  'endfunction()',
  '',
].join('\n');

const GRAMMARS_UNWIRED = [
  'function(_ulsp_add_grammar id src_dir symbol)',
  '    target_compile_options(ts_grammar_${id}_scanner PRIVATE -O2)',
  'endfunction()',
  '',
].join('\n');

const PROTOTYPES_WIRED = [
  'function(ulsp_scanner_prototype_header id symbol out_var)',
  '    file(WRITE "${_header}"',
  '        "void *${symbol}_external_scanner_create(void);\\n"',
  '        "void ${symbol}_external_scanner_destroy(void *);\\n"',
  '        "bool ${symbol}_external_scanner_scan(void *, TSLexer *, const bool *);\\n"',
  '        "unsigned ${symbol}_external_scanner_serialize(void *, char *);\\n"',
  '        "void ${symbol}_external_scanner_deserialize(void *, const char *, unsigned);\\n"',
  '        "unsigned ${symbol}_external_scanner_get_column(TSLexer *);\\n")',
  'endfunction()',
  '',
].join('\n');

/** `scanner`: scanner.c body (null: no scanner.c); `fetchedArchive`: false leaves the cache empty. */
async function check(
  scanner: string | null,
  grammarsCmake = GRAMMARS_WIRED,
  prototypesCmake = PROTOTYPES_WIRED,
  fetchedArchive = true,
) {
  const fx = await fixture({
    'cmake/Grammars.cmake': grammarsCmake,
    'cmake/ScannerPrototypes.cmake': prototypesCmake,
    'third_party/manifest.json': MANIFEST,
    ...(fetchedArchive ? { [`${ARCHIVE}/LICENSE`]: 'MIT', [`${ARCHIVE}/src/parser.c`]: '' } : {}),
    ...(fetchedArchive && scanner !== null ? { [`${ARCHIVE}/src/scanner.c`]: scanner } : {}),
  });
  try {
    return await run(fx.root, { HOME: fx.root, CPM_SOURCE_CACHE: join(fx.root, 'cache') });
  } finally {
    fx.dispose();
  }
}

describe('grammar-scanner-prototypes', () => {
  it('detects empty-parameter definitions and ignores comments and prototypes', () => {
    expect(detect(UNPROTOTYPED)).toEqual(['tree_sitter_demo_external_scanner_create']);
    expect(detect(PROTOTYPED)).toEqual([]);
    expect(
      detect('/* void *x_external_scanner_create() { } */\n// y_external_scanner_create() {}\n'),
    ).toEqual([]);
  });

  it('flags an unprototyped scanner when the header wiring is missing', async () => {
    const findings = await check(UNPROTOTYPED, GRAMMARS_UNWIRED);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.file).toBe('cmake/Grammars.cmake');
    expect(findings[0]?.message).toContain(
      '@grammar-demo/src/scanner.c: tree_sitter_demo_external_scanner_create',
    );
    expect(findings[0]?.message).toContain('ulsp_scanner_prototype_header');
  });

  it('passes the same scanner once every seam is wired', async () => {
    const findings = await check(UNPROTOTYPED);
    expect(findings).toEqual([]);
  });

  it('needs no header once every callback is prototyped', async () => {
    expect(await check(PROTOTYPED, GRAMMARS_UNWIRED, PROTOTYPES_WIRED)).toEqual([]);
    expect(await check(null, GRAMMARS_UNWIRED)).toEqual([]);
  });

  it('flags a scanner whose target does not -include the generated header', async () => {
    const unwiredInclude = GRAMMARS_WIRED.replace(
      '        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-include;${_proto_header}>)',
      '        -O2)',
    );
    expect(unwiredInclude).not.toBe(GRAMMARS_WIRED);
    const findings = await check(UNPROTOTYPED, unwiredInclude);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('-include;${_proto_header}');
  });

  it('flags a scanner whose target never calls the prototype header generator', async () => {
    const unwiredCall = GRAMMARS_WIRED.replace(
      '    ulsp_scanner_prototype_header(${id} "${symbol}" _proto_header)\n',
      '',
    );
    expect(unwiredCall).not.toBe(GRAMMARS_WIRED);
    const findings = await check(UNPROTOTYPED, unwiredCall);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('ulsp_scanner_prototype_header');
  });

  it('flags a header generator missing a prototyped declaration', async () => {
    const partial = PROTOTYPES_WIRED.replace(
      '        "void ${symbol}_external_scanner_destroy(void *);\\n"\n',
      '',
    );
    expect(await check(UNPROTOTYPED, GRAMMARS_WIRED, partial)).toHaveLength(1);
  });

  it('flags a header generator missing any one of the six callbacks', async () => {
    for (const callback of [
      'create',
      'destroy',
      'scan',
      'serialize',
      'deserialize',
      'get_column',
    ]) {
      const partial = PROTOTYPES_WIRED.split('\n')
        .filter((line) => !line.includes(`_external_scanner_${callback}(`))
        .join('\n');
      expect(partial).not.toBe(PROTOTYPES_WIRED);
      expect(await check(UNPROTOTYPED, GRAMMARS_WIRED, partial)).toHaveLength(1);
    }
  });

  it('fails closed when a grammar archive is not fetched, even with wiring present', async () => {
    const findings = await check(UNPROTOTYPED, GRAMMARS_WIRED, PROTOTYPES_WIRED, false);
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
      expect(cpmCaches(fx.root, { HOME: '/h', CPM_SOURCE_CACHE: './relative/cache' })).toEqual([
        '/elsewhere/CPM',
        join(fx.root, 'relative/cache'),
      ]);
    } finally {
      fx.dispose();
    }
  });

  it('ignores an unreadable CMakeCache.txt instead of throwing', async () => {
    const fx = await fixture({});
    try {
      mkdirSync(join(fx.root, 'build/stale/CMakeCache.txt'), { recursive: true });
      expect(cpmCaches(fx.root, { HOME: '/h' })).toEqual(['/h/.cache/CPM']);
    } finally {
      fx.dispose();
    }
  });

  it('passes on this repository, whose fetched scanners really are unprototyped', async () => {
    const archives = await scannerArchives(REPO_ROOT);
    expect(archives.length).toBeGreaterThan(0);
    expect(archives.some((a) => detect(a.scanner).length > 0)).toBe(true);
    expect(await run(REPO_ROOT)).toEqual([]);
  });
});

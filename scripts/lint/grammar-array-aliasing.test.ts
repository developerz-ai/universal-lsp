import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { run } from './grammar-array-aliasing.ts';

const OLD = '#define array_push(self, el) _array__grow((Array *)(self), 1, sizeof(el))\n';
const FIXED = '#define array_push(self, el) _array__grow((void **)&(self)->contents, 1)\n';
const GENEX = '$<$<NOT:$<C_COMPILER_ID:MSVC>>:-fno-strict-aliasing>';

function cmake(parser: string, scanner: string): string {
  return [
    '# a comment naming -fno-strict-aliasing is not the flag',
    `target_compile_options(ts_grammar_\${id} PRIVATE -O2 ${parser})`,
    `target_compile_options(ts_grammar_\${id}_scanner PRIVATE\n    ${scanner})`,
    '',
  ].join('\n');
}

async function check(arrayH: string | null, cmakeText: string) {
  const fx = await fixture({
    'cmake/Grammars.cmake': cmakeText,
    'third_party/grammars/demo/src/parser.c': '',
    ...(arrayH === null ? {} : { 'third_party/grammars/demo/src/tree_sitter/array.h': arrayH }),
  });
  try {
    return await run(fx.root);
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
    expect(findings[0]?.message).toContain('ts_grammar_${id}_scanner');
    expect(findings[0]?.message).toContain('third_party/grammars/demo/src/tree_sitter/array.h');
  });

  it('flags the parser target when only the scanner carries the flag', async () => {
    const findings = await check(OLD, cmake('', GENEX));
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('target_compile_options(ts_grammar_${id} …)');
  });

  it('flags both targets when the flag is gone', async () => {
    expect(await check(OLD, cmake('', ''))).toHaveLength(2);
  });

  it('needs no flag once every array.h is the fixed one', async () => {
    expect(await check(FIXED, cmake('', ''))).toEqual([]);
    expect(await check(null, cmake('', ''))).toEqual([]);
  });

  it('passes on this repository', async () => {
    expect(await run(REPO_ROOT)).toEqual([]);
  });
});

import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { run } from './grammar-sanitize-function.ts';

const GENEX = '$<$<C_COMPILER_ID:Clang,AppleClang>:-fno-sanitize=function>';
const HOME = `set_source_files_properties("\${src_dir}/scanner.c" PROPERTIES COMPILE_OPTIONS\n    "${GENEX}")\n`;
const SCANNER = `target_compile_options(ts_grammar_\${id}_scanner PRIVATE -fno-strict-aliasing)\n`;

async function check(files: Record<string, string>) {
  const fx = await fixture(files);
  try {
    return await run(fx.root);
  } finally {
    fx.dispose();
  }
}

describe('grammar-sanitize-function', () => {
  it('passes the flag on the scanner.c source property, comments naming it aside', async () => {
    const grammars = `# -fno-sanitize=function: C17 6.7.6.3p15\n${SCANNER}${HOME}`;
    expect(await check({ 'cmake/Grammars.cmake': grammars })).toEqual([]);
  });

  it('flags a Grammars.cmake without the flag', async () => {
    const findings = await check({ 'cmake/Grammars.cmake': SCANNER });
    expect(findings).toHaveLength(1);
    expect(findings[0]?.file).toBe('cmake/Grammars.cmake');
    expect(findings[0]?.message).toContain('set_source_files_properties');
  });

  it('flags the flag moved to target_compile_options, where -fsanitize overrides it', async () => {
    const moved = `target_compile_options(ts_grammar_\${id}_scanner PRIVATE ${GENEX})\n`;
    const findings = await check({ 'cmake/Grammars.cmake': moved });
    expect(findings.map((f) => f.line)).toEqual([1, 1]);
    expect(findings[1]?.message).toContain('lack -fno-sanitize=function');
  });

  it('flags the flag spreading to our own targets, presets and workflows', async () => {
    const findings = await check({
      'cmake/Grammars.cmake': HOME,
      'engine/CMakeLists.txt':
        'add_library(x a.cpp)\ntarget_compile_options(x PRIVATE -fno-sanitize=function)\n',
      'CMakePresets.json':
        '{"cacheVariables": {"CMAKE_CXX_FLAGS": "-fno-sanitize=vptr,function"}}\n',
      '.github/workflows/nightly.yml': 'run: cmake -DCMAKE_C_FLAGS=-fno-sanitize=function\n',
    });
    expect(findings.map((f) => `${f.file}:${f.line}`).sort()).toEqual([
      '.github/workflows/nightly.yml:1',
      'CMakePresets.json:1',
      'engine/CMakeLists.txt:2',
    ]);
  });

  it('passes on this repo', async () => {
    expect(await run(REPO_ROOT)).toEqual([]);
  });
});

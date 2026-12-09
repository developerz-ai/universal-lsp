import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { run } from './grammar-scanner-prototypes.ts';

const HEADER = `file(CONFIGURE OUTPUT "\${_proto}"
    CONTENT "void *\${symbol}_external_scanner_create(void);\\n")
`;
const FORCED = `target_compile_options(ts_grammar_\${id}_scanner PRIVATE
    "$<IF:$<C_COMPILER_ID:MSVC>,/FI\${_proto},-include\${_proto}>")
`;
const CLANG = JSON.stringify({
  configurePresets: [
    {
      name: 'asan',
      cacheVariables: { CMAKE_C_COMPILER: 'clang', CMAKE_CXX_COMPILER: 'clang++' },
    },
  ],
});

async function check(files: Record<string, string>) {
  const fx = await fixture(files);
  try {
    return await run(fx.root);
  } finally {
    fx.dispose();
  }
}

const healthy = (): Record<string, string> => ({
  'cmake/Grammars.cmake': `# not -fno-sanitize=function: see the note\n${HEADER}${FORCED}`,
  'CMakePresets.json': CLANG,
});

describe('grammar-scanner-prototypes', () => {
  it('passes the forced prototype under a clang asan preset, comments aside', async () => {
    expect(await check(healthy())).toEqual([]);
  });

  it('reads an escaped quote inside the header text as part of it', async () => {
    const quoted = HEADER.replace('void *', '/* say \\"hi\\" */\\nvoid *');
    expect(await check({ ...healthy(), 'cmake/Grammars.cmake': `${quoted}${FORCED}` })).toEqual([]);
  });

  it('skips CMake bracket comments, keeping line numbers', async () => {
    const findings = await check({
      ...healthy(),
      'toolchain.cmake':
        '#[==[ a note:\n  -fno-sanitize=undefined\n]] still the note ]==]\n' +
        'add_compile_options(-fno-sanitize=undefined)\n',
    });
    expect(findings.map((f) => `${f.file}:${f.line}`)).toEqual(['toolchain.cmake:4']);
  });

  it('reads comments as CMake does: no bracket inside a line comment, no # inside quotes', async () => {
    const findings = await check({
      ...healthy(),
      'a.cmake': '# See #[[\nadd_compile_options(-fno-sanitize=undefined)\n# ]]\n',
      'b.cmake': 'set(F "a#b -fno-sanitize=function")\n',
      'c.cmake': 'set(F [[a#b]] -fno-sanitize=function)\n',
      // Escapes in an unquoted argument: `\#` is text, `\"` opens no string.
      'd.cmake': 'set(F -DNOTE=\\#tag\\ -fno-sanitize=undefined)\n',
      'e.cmake': 'set(F a\\") # -fno-sanitize=function\nset(G "")\n',
    });
    expect(findings.map((f) => `${f.file}:${f.line}`).sort()).toEqual([
      'a.cmake:2',
      'b.cmake:1',
      'c.cmake:1',
      'd.cmake:1',
    ]);
  });

  it('flags scanners without the forced prototype', async () => {
    const blockComment = HEADER.replace('void *', '/* void *').replace('(void);', '(void); */');
    const lineComment = HEADER.replace('void *', '// void *');
    // CMake turns `\\n` into a backslash and an `n`, not a newline: still one C line.
    const escapedNewline = HEADER.replace('void *', '// note\\\\nvoid *');
    // A backslash-newline splices lines before C strips comments.
    const spliced = HEADER.replace('void *', '// note\\\\\\nvoid *');
    // Clang splices a backslash before CRLF, and before trailing blanks too.
    const splicedCrlf = HEADER.replace('void *', '// note\\\\\\r\\nvoid *');
    const splicedBlank = HEADER.replace('void *', '// note\\\\ \\nvoid *');
    for (const grammars of [
      HEADER,
      FORCED,
      `${blockComment}${FORCED}`,
      `${lineComment}${FORCED}`,
      `${escapedNewline}${FORCED}`,
      `${spliced}${FORCED}`,
      `${splicedCrlf}${FORCED}`,
      `${splicedBlank}${FORCED}`,
    ]) {
      const findings = await check({ ...healthy(), 'cmake/Grammars.cmake': grammars });
      expect(findings).toHaveLength(1);
      expect(findings[0]?.file).toBe('cmake/Grammars.cmake');
      expect(findings[0]?.message).toContain('forced create() prototype');
    }
  });

  it('flags -fno-sanitize=function anywhere, the grammar scanners included', async () => {
    const findings = await check({
      ...healthy(),
      'cmake/Grammars.cmake': `${HEADER}${FORCED}set_source_files_properties(s.c PROPERTIES COMPILE_OPTIONS -fno-sanitize=function)\n`,
      'engine/CMakeLists.txt':
        'add_library(x a.cpp)\ntarget_compile_options(x PRIVATE -fno-sanitize=function)\n',
      'CMakePresets.json': CLANG.replace(
        '"clang++"',
        '"clang++","CMAKE_CXX_FLAGS":"-fno-sanitize=vptr,function"',
      ),
      '.github/workflows/nightly.yml': 'run: cmake -DCMAKE_C_FLAGS=-fno-sanitize=function\n',
      '.github/workflows/fuzz.yaml': 'run: cmake -DCMAKE_C_FLAGS=-fno-sanitize=function\n',
      'toolchain.cmake': 'set(CMAKE_C_FLAGS "-fno-sanitize=function")\n',
      'bench/CMakeLists.txt': 'add_compile_options(-fno-sanitize=function)\n',
    });
    expect(findings.map((f) => `${f.file}:${f.line}`).sort()).toEqual([
      '.github/workflows/fuzz.yaml:1',
      '.github/workflows/nightly.yml:1',
      'CMakePresets.json:1',
      'bench/CMakeLists.txt:1',
      'cmake/Grammars.cmake:5',
      'engine/CMakeLists.txt:2',
      'toolchain.cmake:1',
    ]);
  });

  it('flags the sanitizer groups that contain function', async () => {
    const findings = await check({
      ...healthy(),
      'a.cmake': 'add_compile_options(-fno-sanitize=vptr,undefined)\n',
      'b.cmake': 'add_compile_options(-fno-sanitize=all)\n',
      'c.cmake': 'add_compile_options(-fno-sanitize=alignment -fno-sanitize-recover=undefined)\n',
    });
    expect(findings.map((f) => f.file).sort()).toEqual(['a.cmake', 'b.cmake']);
  });

  it('skips build trees, which hold third-party CMake', async () => {
    const findings = await check({
      ...healthy(),
      'build/dev/_deps/x/CMakeLists.txt': 'add_compile_options(-fno-sanitize=function)\n',
    });
    expect(findings).toEqual([]);
  });

  it('flags an asan preset that is not clang', async () => {
    const gcc = CLANG.replace('"clang"', '"gcc"');
    const findings = await check({ ...healthy(), 'CMakePresets.json': gcc });
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('asan');
  });

  it('passes on this repo', async () => {
    expect(await run(REPO_ROOT)).toEqual([]);
  });
});

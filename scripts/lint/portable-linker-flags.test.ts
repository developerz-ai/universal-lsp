import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { enclosingConditions, linkOptionLines, run } from './portable-linker-flags.ts';

describe('portable-linker-flags', () => {
  it('handles escapes, decoded names, condition tokens and actual probes', async () => {
    const fx = await fixture({
      'CMakeLists.txt': [
        'message(STATUS a\\#b)',
        'set(label foo\\(bar)',
        'add_link_options(-Wl,--as-needed)',
        'set("CMAKE_EXE_LINKER_FLAGS" "-Wl,--as-needed")',
        'if("x AND NOT APPLE AND y" STREQUAL "x AND NOT APPLE AND y")',
        ' add_link_options(-Wl,-z,pack-relative-relocs)',
        'endif()',
        'set(ULSP_HAS_PACK_RELATIVE_RELOCS ON)',
        'if(ULSP_HAS_PACK_RELATIVE_RELOCS)',
        ' add_link_options(-Wl,-z,pack-relative-relocs)',
        'endif()',
        `add_link_options("$<$<BOOL:\${ULSP_HAS_PACK_RELATIVE_RELOCS}>:-Wl,-z,pack-relative-relocs>")`,
        'add_link_options("$<$<NOT:$<PLATFORM_ID:Darwin>>:\\',
        '-Wl,-z,pack-relative-relocs>")',
        'check_linker_flag(CXX "-Wl,-z,pack-relative-relocs" PROBED)',
        'if(PROBED)',
        ' add_link_options(-Wl,-z,pack-relative-relocs)',
        'endif()',
        `add_link_options("$<$<BOOL:\${PROBED}>:-Wl,-z,pack-relative-relocs>")`,
        'add_link_options("$<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,-z,pack-relative-relocs>;\\',
        '-Wl,-z,pack-relative-relocs")',
      ].join('\n'),
    });
    try {
      expect((await run(fx.root)).map((f) => f.line)).toEqual([3, 4, 6, 10, 12, 21]);
    } finally {
      fx.dispose();
    }
  });
  it('parses actual multiline CMake commands and comments', async () => {
    const fx = await fixture({
      'CMakeLists.txt': [
        'message(STATUS "Do not use add_link_options(-Wl,--as-needed)")',
        '#[=[',
        'add_link_options(-Wl,--as-needed)',
        ']=]',
        'ADD_LINK_OPTIONS(-L/opt//lib -Wl,--as-needed)',
        'set(',
        ' CMAKE_EXE_LINKER_FLAGS "-Wl,--as-needed")',
        'if(',
        ' NOT APPLE',
        ')',
        ' add_link_options(-Wl,-z,pack-relative-relocs)',
        'endif()',
      ].join('\n'),
    });
    try {
      expect((await run(fx.root)).map((f) => f.line)).toEqual([5, 7]);
    } finally {
      fx.dispose();
    }
  });

  it('rejects unsafe branches and unrelated or negated gates', async () => {
    const fx = await fixture({
      'CMakeLists.txt': [
        'if(APPLE)',
        ' add_link_options(-Wl,-z,pack-relative-relocs)',
        'else()',
        ' add_link_options(-Wl,-z,pack-relative-relocs)',
        'endif()',
        'if(NOT ULSP_HAS_PACK_RELATIVE_RELOCS)',
        ' add_link_options(-Wl,-z,pack-relative-relocs)',
        'endif()',
        'if(NOT APPLE OR SOME_OTHER_CONDITION)',
        ' add_link_options(-Wl,-z,pack-relative-relocs)',
        'endif()',
        'add_link_options("$<$<PLATFORM_ID:Darwin>:-Wl,-z,pack-relative-relocs>")',
      ].join('\n'),
    });
    try {
      expect((await run(fx.root)).map((f) => f.line)).toEqual([2, 7, 10, 12]);
    } finally {
      fx.dispose();
    }
  });
  it('rejects ungated relr alongside a gated occurrence in one argument', async () => {
    const fx = await fixture({
      'CMakeLists.txt': [
        'add_link_options("$<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,-z,pack-relative-relocs>;-Wl,-z,pack-relative-relocs")',
        'add_link_options("$<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,-z,pack-relative-relocs>")',
      ].join('\n'),
    });
    try {
      expect((await run(fx.root)).map((f) => f.line)).toEqual([1]);
    } finally {
      fx.dispose();
    }
  });

  it('flags --as-needed in a CMake link option, naming the flag and the fix', async () => {
    const fx = await fixture({
      'cmake/CompilerWarnings.cmake': 'add_link_options(-Wl,--as-needed)\n',
    });
    try {
      const findings = await run(fx.root);
      expect(findings).toHaveLength(1);
      expect(findings[0]?.file).toBe('cmake/CompilerWarnings.cmake');
      expect(findings[0]?.line).toBe(1);
      expect(findings[0]?.message).toContain('--as-needed');
      expect(findings[0]?.message).toContain('Apple ld');
      expect(findings[0]?.message).toContain('Remove it');
    } finally {
      fx.dispose();
    }
  });

  it('does not flag prose, probes, or options outside link commands', async () => {
    const fx = await fixture({
      'cmake/CompilerWarnings.cmake': [
        '# --as-needed broke the darwin build: do not add it again',
        'check_linker_flag(CXX -Wl,--as-needed ULSP_HAS_AS_NEEDED)',
        'target_compile_options(ulsp_warnings INTERFACE -Wl,--as-needed)',
        'message(STATUS "the --as-needed option is not portable")',
      ].join('\n'),
    });
    try {
      expect(await run(fx.root)).toEqual([]);
    } finally {
      fx.dispose();
    }
  });

  it('flags an unconditional pack-relative-relocs option', async () => {
    const fx = await fixture({
      'CMakeLists.txt': [
        'cmake_minimum_required(VERSION 3.24)',
        'add_link_options("LINKER:-z,pack-relative-relocs")',
      ].join('\n'),
    });
    try {
      const findings = await run(fx.root);
      expect(findings).toHaveLength(1);
      expect(findings[0]?.file).toBe('CMakeLists.txt');
      expect(findings[0]?.line).toBe(2);
      expect(findings[0]?.message).toContain('pack-relative-relocs');
    } finally {
      fx.dispose();
    }
  });

  it('allows relr behind a probe result or a platform gate', async () => {
    const fx = await fixture({
      'engine/CMakeLists.txt': [
        'check_linker_flag(CXX "-Wl,-z,pack-relative-relocs" ULSP_HAS_PACK_RELATIVE_RELOCS)',
        'if(ULSP_HAS_PACK_RELATIVE_RELOCS)',
        '  add_link_options("LINKER:-z,pack-relative-relocs")',
        'endif()',
        'if(NOT APPLE)',
        '  target_link_options(ulsp_engine INTERFACE -Wl,-z,pack-relative-relocs)',
        'endif()',
      ].join('\n'),
    });
    try {
      expect(await run(fx.root)).toEqual([]);
    } finally {
      fx.dispose();
    }
  });

  it('does not flag a relr option inside an unrelated conditional', async () => {
    const fx = await fixture({
      'engine/CMakeLists.txt': [
        'if(ULSP_WERROR)',
        '  add_link_options("LINKER:-z,pack-relative-relocs")',
        'endif()',
      ].join('\n'),
    });
    try {
      const findings = await run(fx.root);
      expect(findings).toHaveLength(1);
      expect(findings[0]?.line).toBe(2);
    } finally {
      fx.dispose();
    }
  });

  it('tracks multiline link commands and CMake comment tails', async () => {
    const fx = await fixture({
      'cmake/BuildSpeed.cmake': [
        'add_link_options(',
        '  -Wl,--as-needed # this used to be safe',
        ')',
      ].join('\n'),
    });
    try {
      const findings = await run(fx.root);
      expect(findings.map((f) => `${f.file}:${f.line}`)).toEqual(['cmake/BuildSpeed.cmake:2']);
    } finally {
      fx.dispose();
    }
  });

  it('reports link-option lines and their enclosing conditions', () => {
    const lines = [
      'if(ULSP_WERROR)',
      '  add_link_options(',
      '    -Wl,--as-needed',
      '  )',
      'endif()',
    ];
    expect(linkOptionLines(lines)).toEqual([1, 2, 3]);
    expect(enclosingConditions(lines)[3]).toEqual(['ULSP_WERROR']);
  });

  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });
});

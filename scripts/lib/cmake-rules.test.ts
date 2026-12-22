import { describe, expect, it } from 'bun:test';

import { buildRules, sameRules } from './cmake-rules.ts';

const BASE = `# The engine.
add_library(ulsp_engine STATIC
    src/a.cpp   # one
    src/b.cpp)
target_include_directories(ulsp_engine PUBLIC include)
if(WIN32)
    target_sources(ulsp_engine PRIVATE src/socket_win.cpp)
endif()
ulsp_add_test(engine_a_test
    SOURCES a_test.cpp
    LINK    ulsp::engine)
set_source_files_properties(src/a.cpp PROPERTIES COMPILE_DEFINITIONS A=1)
`;
/** From BASE to `text` and back: neither side is special. */
const same = (text: string) => {
  expect(sameRules(text, BASE)).toBe(sameRules(BASE, text));
  return sameRules(BASE, text);
};

describe('how a CMakeLists.txt builds, whatever it builds', () => {
  it('is unchanged by a source, a suite, a comment or the layout', () => {
    expect(same(BASE.replace('    src/b.cpp)', '    src/b.cpp\n    src/new/c.cpp)'))).toBe(true);
    expect(same(BASE.replace('    src/a.cpp   # one\n', ''))).toBe(true);
    expect(same(`${BASE}\nulsp_add_test(engine_new_test SERIAL\n  SOURCES n.cpp)\n`)).toBe(true);
    expect(same(`${BASE}\nulsp_add_test(engine_new_test LISTED_CASES\n  SOURCES n.cpp)\n`)).toBe(
      true,
    );
    expect(same(BASE.replace('# The engine.', '# Something ( else "entirely'))).toBe(true);
    expect(same(BASE.replaceAll('\n    ', '\n'))).toBe(true);
  });

  it('is changed by a new suite only when it links more than our own targets', () => {
    const added = (rest: string) => same(`${BASE}ulsp_add_test(engine_new_test ${rest})\n`);
    for (const rest of [
      'SOURCES n_test.cpp LINK ulsp::engine vendor::asio graph-lite::graph-lite ulsp_micro_kernels',
      'SERIAL SOURCES n_test.cpp PROCESSORS 4 LABELS concurrency integration LINK ulsp::index',
    ])
      expect({ rest, same: added(rest) }).toEqual({ rest, same: true });
    const variable = '$' + '{chosen_elsewhere}';
    for (const rest of [
      'SOURCES n_test.cpp LINK ulsp::engine ws2_32',
      'SOURCES n_test.cpp LINK DBGHELP',
      'SOURCES n_test.cpp LINK constructor',
      'SOURCES n_test.cpp LINK "$<$<PLATFORM_ID:Windows>:ulsp::engine>"',
      'SOURCES n_test.cpp LINK "-framework CoreServices"',
      `SOURCES ${variable} LINK ulsp::engine`,
      `SOURCES n_test.cpp GTEST_MAIN ${variable} LINK ulsp::engine`,
    ])
      expect({ rest, same: added(rest) }).toEqual({ rest, same: false });
    // Below a way out of the file, every line stands in the condition that did not take it.
    const left = `${BASE}if(NOT WIN32)\n  return()\nendif()\n`;
    expect(sameRules(left, `${left}ulsp_add_test(engine_new_test SOURCES n.cpp)\n`)).toBe(false);
    // One that is there and starts to: the suite's name is no excuse.
    expect(same(BASE.replace('ulsp::engine)', 'ulsp::engine ws2_32)'))).toBe(false);
  });

  it('is changed by how a suite that was there is built, not by its sources', () => {
    expect(same(BASE.replace('SOURCES a_test.cpp', 'SOURCES a_test.cpp b_test.cpp'))).toBe(true);
    for (const [from, to] of [
      ['LINK    ulsp::engine)', 'LINK    ulsp::engine ws2_32)'],
      ['engine_a_test\n', 'engine_a_test SERIAL\n'],
    ] as const)
      expect({ to, same: same(BASE.replace(from, to)) }).toEqual({ to, same: false });
  });

  it('is changed by which source has a setting of its own', () => {
    expect(same(BASE.replace('properties(src/a.cpp', 'properties(src/b.cpp'))).toBe(false);
    expect(same(BASE.replace('properties(src/a.cpp', 'properties(src/a.cpp src/b.cpp'))).toBe(
      false,
    );
  });

  it('is changed by an option, a library, and what one platform alone builds', () => {
    for (const [from, to] of [
      ['PUBLIC include', 'PUBLIC include src'],
      ['STATIC', 'SHARED'],
      ['src/socket_win.cpp', 'src/socket_win.cpp src/pipe_win.cpp'],
      ['if(WIN32)', 'if(WIN32 OR APPLE)'],
      ['endif()\n', 'endif()\ntarget_compile_options(ulsp_engine PRIVATE -O2)\n'],
      ['endif()\n', 'endif()\nfind_package(Threads REQUIRED)\n'],
    ] as const)
      expect({ to, same: same(BASE.replace(from, to)) }).toEqual({ to, same: false });
    // A suite one platform alone has, and a source that moves under a condition.
    const suite = 'ulsp_add_test(engine_win_test SOURCES w.cpp)';
    expect(same(BASE.replace('endif()', `${suite}\nendif()`))).toBe(false);
    expect(same(BASE.replace('PRIVATE src/', 'PRIVATE src/b.cpp src/'))).toBe(false);
  });

  it('keeps what a string or a bracket argument says, a # in it included', () => {
    const text = (value: string) => `set(X "${value}")\nset(Y [[${value}]])\n`;
    expect(buildRules(text('a # b.cpp'))).toBe('set ( X "a # b.cpp" )\nset ( Y [[a # b.cpp]] )');
  });
});

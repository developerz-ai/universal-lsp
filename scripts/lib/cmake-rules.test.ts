import { describe, expect, it } from 'bun:test';

import { buildRules } from './cmake-rules.ts';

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
`;
const same = (text: string) => buildRules(text) === buildRules(BASE);

describe('how a CMakeLists.txt builds, whatever it builds', () => {
  it('is unchanged by a source, a suite, a comment or the layout', () => {
    expect(same(BASE.replace('    src/b.cpp)', '    src/b.cpp\n    src/new/c.cpp)'))).toBe(true);
    expect(same(BASE.replace('    src/a.cpp   # one\n', ''))).toBe(true);
    expect(same(`${BASE}\nulsp_add_test(engine_new_test SERIAL\n  SOURCES n.cpp (x))\n`)).toBe(
      true,
    );
    expect(same(BASE.replace('# The engine.', '# Something ( else "entirely'))).toBe(true);
    expect(same(BASE.replaceAll('\n    ', '\n'))).toBe(true);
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
    expect(buildRules(text('a # b.cpp'))).toBe('set ( X "a # b.cpp" ) set ( Y [[a # b.cpp]] )');
  });
});

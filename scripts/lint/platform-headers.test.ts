import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run, unguardedLine } from './platform-headers.ts';

const guarded = (body: string) =>
  `// why\n#ifndef X_HPP\n#define X_HPP\n${body}\n#endif // X_HPP\n`;
const at = (text: string) => unguardedLine(text, '_WIN32');

describe('unguardedLine', () => {
  it('accepts the check inside an include guard or after #pragma once', () => {
    const body = '#ifndef NOMINMAX\n#define NOMINMAX\n#endif\n#include <windows.h>\nint f();';
    expect(at(guarded(`#if defined(_WIN32)\n${body}\n#endif // _WIN32`))).toBeNull();
    expect(at(`#pragma once\n\n#ifdef _WIN32\n${body}\n#endif\n`)).toBeNull();
  });

  it('names the first line another platform would compile', () => {
    expect(at(guarded('#include <windows.h>'))).toBe(4);
    expect(at(guarded('#if defined(_WIN32)\nint f();\n#endif\nint g();'))).toBe(7);
    expect(at(guarded('#if defined(_WIN32)\nint f();\n#else\nint g();\n#endif'))).toBe(6);
    expect(at(guarded('#if !defined(_WIN32)\nint f();\n#endif'))).toBe(4);
    expect(at(guarded('#if defined(__APPLE__)\nint f();\n#endif'))).toBe(4);
  });
});

describe('platform-headers', () => {
  it('reads each platform suffix against its own macro', async () => {
    const fx = await fixture({
      'engine/src/a_win.hpp': guarded('#if defined(_WIN32)\nint f();\n#endif'),
      'engine/src/b_mac.hpp': guarded('#if defined(_WIN32)\nint f();\n#endif'),
      'tests/engine/c_windows.hpp': 'int f();\n',
      'engine/src/window.hpp': 'int f();\n',
    });
    try {
      expect((await run(fx.root)).map(({ file, line }) => `${file}:${line}`)).toEqual([
        'engine/src/b_mac.hpp:4',
        'tests/engine/c_windows.hpp:1',
      ]);
    } finally {
      fx.dispose();
    }
  });

  it('reads a Windows or macOS source too, which clang-tidy also parses on Linux', async () => {
    const fx = await fixture({
      'engine/src/a_win.cpp': '// why\n#if defined(_WIN32)\nint f() { return 1; }\n#endif\n',
      'engine/src/b_mac.cpp': '// why\n#include <mach-o/dyld.h>\n',
      'engine/src/c_linux.cpp': '#include <link.h>\n',
    });
    try {
      expect((await run(fx.root)).map(({ file, line }) => `${file}:${line}`)).toEqual([
        'engine/src/b_mac.cpp:2',
      ]);
    } finally {
      fx.dispose();
    }
  });

  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });
});

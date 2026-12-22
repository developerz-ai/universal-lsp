import { describe, expect, it } from 'bun:test';

import { run } from './lib/cmd.ts';
import { PINNED_CLANG_TIDY } from './lib/prereqs.ts';
import { scratchDir } from './lib/scratch.ts';

// The clang beside the pinned clang-tidy.
const CLANG = PINNED_CLANG_TIDY.replace('clang-tidy', 'clang++');

/**
 * Why cmake/BuildSpeed.cmake precompiles nothing on Windows. A `throw` for that target names
 * the exception's copy constructor in a table, which std::exception_ptr calls to copy it.
 * From a precompiled header clang writes 0 there: 18 does, and so does the 22 CI's cells have.
 */
describe('an exception thrown in a precompiled header, on Windows', () => {
  it.skipIf(Bun.which(CLANG) === null)('has no copy constructor yet', async () => {
    using scratch = scratchDir('ulsp-pch-exceptions-');
    await Bun.write(
      `${scratch.dir}/error.hpp`,
      'struct Error { Error(); Error(const Error&); ~Error(); void* owned; };\n' +
        'inline void fail() { throw Error(); }\n',
    );
    await Bun.write(`${scratch.dir}/use.cpp`, 'void use() { fail(); }\n');
    const clang = async (...args: string[]) => {
      const target = ['--target=x86_64-pc-windows-msvc', '-fexceptions', '-fcxx-exceptions'];
      const done = await run([CLANG, ...target, ...args], scratch.dir);
      if (done.code !== 0) throw new Error(done.stderr);
      return done.stdout;
    };
    const emit = ['-S', '-emit-llvm', '-o', '-', 'use.cpp'];
    // The mangled name of Error(const Error&).
    const copies = (ir: string) => /CatchableType \{.*@"\?\?0Error@@QEAA@AEBU0@@Z"/.test(ir);
    expect(copies(await clang('-include', 'error.hpp', ...emit))).toBe(true);
    await clang('-x', 'c++-header', 'error.hpp', '-o', 'error.pch');
    // Once this is true, and Windows's clang is as new: precompile there too.
    expect(copies(await clang('-include-pch', 'error.pch', ...emit))).toBe(false);
  });
});

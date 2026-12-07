import { describe, expect, it } from 'bun:test';

import { FORBIDDEN, parseCtest, runtimeLibs, sandboxScript, shq, summarize } from './sandbox.ts';

describe('ctest JSON', () => {
  it('reads command and working directory', () => {
    const json = {
      tests: [
        {
          name: 'engine_x_test',
          command: ['/b/engine_x_test', '--gtest_brief=1'],
          properties: [{ name: 'WORKING_DIRECTORY', value: '/b/tests' }],
        },
      ],
    };
    expect(parseCtest(json)).toEqual([
      { name: 'engine_x_test', command: ['/b/engine_x_test', '--gtest_brief=1'], cwd: '/b/tests' },
    ]);
  });
  it('refuses an unbuilt test instead of silently skipping it', () => {
    expect(() => parseCtest({ tests: [{ name: 'x_NOT_BUILT' }] })).toThrow('not built');
    expect(() => parseCtest({})).toThrow('no tests');
  });
});

describe('sandbox script', () => {
  const script = sandboxScript(
    [{ name: "it's", command: ['/b/t', '--x'], cwd: '/b' }],
    '/b/ulsp',
    '/src/fixture',
  );
  it('asserts every forbidden tool is absent before running anything', () => {
    const guard = script.indexOf('SANDBOX-BROKEN');
    expect(guard).toBeGreaterThan(0);
    expect(guard).toBeLessThan(script.indexOf('PASS'));
    for (const tool of ['gcc', 'git', 'curl']) expect(FORBIDDEN).toContain(tool);
  });
  it('quotes paths and names', () => {
    expect(shq("a'b")).toBe(`'a'\\''b'`);
    expect(script).toContain(`(cd '/b' && '/b/t' '--x'`);
    expect(script).toContain(`echo "PASS it's"`);
    expect(script.trimEnd().endsWith('exit $fails')).toBe(true);
  });
  it('summarizes the run', () => {
    const s = summarize('sandbox ok\nPASS a\nFAIL b\nboom\nPASS c\n');
    expect(s).toEqual({ passed: ['a', 'c'], failed: ['b'], broken: null });
    expect(summarize('SANDBOX-BROKEN git is present').broken).toContain('git');
  });
});

describe('runtimeLibs', () => {
  it('keeps the C++ runtime from ldd, nothing else', () => {
    const ldd = [
      '\tlinux-vdso.so.1 (0x0000)',
      '\tlibgraph-lite.so.0.1.0 => /b/graph-lite/libgraph-lite.so.0.1.0 (0x1)',
      '\tlibgcc_s.so.1 => /lib/x86_64-linux-gnu/libgcc_s.so.1 (0x2)',
      '\tlibstdc++.so.6 => /lib/x86_64-linux-gnu/libstdc++.so.6 (0x3)',
      '\tlibc.so.6 => /lib/x86_64-linux-gnu/libc.so.6 (0x4)',
    ].join('\n');
    expect(runtimeLibs(ldd)).toEqual([
      '/lib/x86_64-linux-gnu/libgcc_s.so.1',
      '/lib/x86_64-linux-gnu/libstdc++.so.6',
    ]);
  });
});

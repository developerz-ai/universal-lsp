import { describe, expect, it } from 'bun:test';

import { listedTests, testsOf } from './ctest-list.ts';

const property = (name: string, value: unknown) => ({ name, value });

describe('the tests ctest lists', () => {
  it('are read with all that running them takes', () => {
    const [gtest, plain] = testsOf([
      {
        name: 'a_test.Every/Case.Holds/two  # GetParam() = 8-byte object <F0-23>',
        command: [
          '/b/a_test',
          '--gtest_filter=Every/Case.Holds/1',
          '--gtest_also_run_disabled_tests',
        ],
        properties: [
          property('ENVIRONMENT', ['A=1', 'B=x=y']),
          property('LABELS', ['unit', 'isolated']),
          property('PROCESSORS', 4),
          property('SKIP_REGULAR_EXPRESSION', ['\\[  SKIPPED \\]']),
          property('WORKING_DIRECTORY', '/b/tests'),
        ],
      },
      {
        name: 'cli_smoke.version',
        command: ['/b/ulsp', '--version'],
        properties: [
          property('PASS_REGULAR_EXPRESSION', ['^1\n$']),
          property('WORKING_DIRECTORY', '/b'),
        ],
      },
    ]);
    expect(gtest).toMatchObject({
      name: 'a_test.Every/Case.Holds/two',
      suite: 'a_test',
      filter: 'Every/Case.Holds/1',
      cwd: '/b/tests',
      env: { A: '1', B: 'x=y' },
      slots: 4,
      isolated: true,
    });
    expect(plain).toMatchObject({ passes: ['^1\n$'], slots: 1, isolated: false, env: {} });
    expect(plain).not.toHaveProperty('filter');
  });

  it('leave out one that is disabled, and keep one that was not built: it fails', () => {
    const off = { name: 'a.A.t', command: ['x'], properties: [property('DISABLED', true)] };
    expect(testsOf([off, { name: 'b_test_NOT_BUILT' }])).toMatchObject([
      { name: 'b_test_NOT_BUILT', argv: [] },
    ]);
  });

  it('are refused when one asks for what the runner does not do', () => {
    const locked = {
      name: 'a.A.t',
      command: ['x'],
      properties: [property('RESOURCE_LOCK', ['db'])],
    };
    expect(() => testsOf([locked])).toThrow("'a.A.t' the property RESOURCE_LOCK");
  });

  it('are refused when ctest printed something else', () => {
    expect(() => listedTests('{}')).toThrow('no `tests` array');
    expect(() => listedTests('CMake Error')).toThrow('what is no JSON');
  });
});

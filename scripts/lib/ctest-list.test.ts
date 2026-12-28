import { describe, expect, it } from 'bun:test';

import { alternativesOf, listedTests, testsOf } from './ctest-list.ts';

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

  it('are read as CMake 4.5 prints them, with what is said for others', () => {
    // gtest_discover_tests of CMake 4.5.1, and all else ctest prints that changes no run.
    const [test] = testsOf([
      {
        name: 'a_test.Every/Case.Holds/two',
        backtrace: 1,
        command: [
          '/b/a_test',
          '--gtest_filter=Every/Case.Holds/1',
          '--gtest_also_run_disabled_tests',
        ],
        properties: [
          property('ATTACHED_FILES_ON_FAIL', ['c.txt']),
          property('ATTACHED_FILES', ['a.txt', 'b.txt']),
          property('COST', 5.0),
          property('LABELS', ['unit']),
          property('MEASUREMENT', [{ measurement: 'm', value: '1' }]),
          property('SKIP_REGULAR_EXPRESSION', ['\\[  SKIPPED \\]']),
          property('WORKING_DIRECTORY', '/b/tests'),
          property('DEF_SOURCE_LINE', '/r/tests/a_test.cpp:12'),
        ],
      },
    ]);
    expect(test).toMatchObject({
      name: 'a_test.Every/Case.Holds/two',
      filter: 'Every/Case.Holds/1',
      cwd: '/b/tests',
      slots: 1,
      isolated: false,
      env: {},
    });
  });

  it('leave out one that is disabled, and keep one that was not built: it fails', () => {
    const off = { name: 'a.A.t', command: ['x'], properties: [property('DISABLED', true)] };
    expect(testsOf([off, { name: 'b_test_NOT_BUILT' }])).toMatchObject([
      { name: 'b_test_NOT_BUILT', argv: [] },
    ]);
  });

  it('are refused when one asks for what the runner does not do', () => {
    // As CMake 4.5.1 prints them. ctest prints a property it does not know itself as well.
    for (const [name, value] of [
      ['DEPENDS', ['other']],
      ['ENVIRONMENT_MODIFICATION', ['B=set:2']],
      ['FAIL_REGULAR_EXPRESSION', ['bad']],
      ['FIXTURES_CLEANUP', ['g']],
      ['FIXTURES_REQUIRED', ['h']],
      ['FIXTURES_SETUP', ['f']],
      ['GENERATED_RESOURCE_SPEC_FILE', '/r.json'],
      ['PROCESSOR_AFFINITY', true],
      ['REQUIRED_FILES', ['/q']],
      ['RESOURCE_ERROR_ACTION', 'SKIP'],
      ['RESOURCE_GROUPS', [{ requirements: [{ '.type': 'gpus', slots: 1 }] }]],
      ['RESOURCE_LOCK', ['db']],
      ['RUN_SERIAL', true],
      ['SKIP_RETURN_CODE', 77],
      ['TIMEOUT', 5.0],
      ['TIMEOUT_AFTER_MATCH', { regex: ['ready'], timeout: 3.0 }],
      ['TIMEOUT_SIGNAL_GRACE_PERIOD', 2.0],
      ['TIMEOUT_SIGNAL_NAME', 'SIGINT'],
      ['WILL_FAIL', true],
      ['MY_OWN_PROPERTY', 'x'],
    ] as const) {
      const asks = { name: 'a.A.t', command: ['x'], properties: [property(name, value)] };
      expect(() => testsOf([asks])).toThrow(`'a.A.t' the property ${name},`);
    }
  });

  it('are refused when ctest printed something else', () => {
    expect(() => listedTests('{}')).toThrow('no `tests` array');
    expect(() => listedTests('CMake Error')).toThrow('what is no JSON');
  });
});

describe('alternativesOf', () => {
  it('reads each branch of a regex as a regex of its own', () => {
    for (const [regex, branches] of [
      ['Pool', ['Pool']],
      ['Pool|PrivateDir', ['Pool', 'PrivateDir']],
      ['^(engine_a|engine_b)\\.', ['^(engine_a)\\.', '^(engine_b)\\.']],
      // The first group that has any: what is behind it is the same for each.
      ['^(a|b)(\\.|_NOT_BUILT$)', ['^(a)(\\.|_NOT_BUILT$)', '^(b)(\\.|_NOT_BUILT$)']],
      ['a(b(c|d)|e)', ['a(b(c|d))', 'a(e)']],
      ['a[|(]b\\|c|d', ['a[|(]b\\|c', 'd']],
      ['^engine_', ['^engine_']],
    ] as const)
      expect({ regex, branches: alternativesOf(regex) }).toEqual({
        regex,
        branches: [...branches],
      });
  });
});

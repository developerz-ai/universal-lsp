import { describe, expect, it } from 'bun:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

import type { Test } from './ctest-list.ts';
import { REPO_ROOT } from './git.ts';
import { outputOf, parseRecord, runProcess } from './test-process.ts';

/** A suite as gtest and test_record.cpp make one: what its tests do is in their names. */
const SUITE = `
const { appendFileSync, readFileSync } = require('node:fs');
const args = process.argv.slice(1);
const flags = args.find((a) => a.startsWith('--gtest_flagfile='));
const lines = flags ? readFileSync(flags.split('=')[1], 'utf8').trim().split('\\n') : args;
const say = (line) => appendFileSync(process.env.ULSP_TEST_RECORD, line + '\\n');
for (const name of lines.find((a) => a.startsWith('--gtest_filter=')).split('=')[1].split(':')) {
  say('begin ' + name);
  console.log('[ RUN      ] ' + name);
  console.error('flags ' + lines.slice(1).join(' ') + ', LEVEL ' + process.env.LEVEL);
  if (name === 'A.dies') process.exit(3);
  if (name === 'A.hangs') Bun.sleepSync(60_000);
  say('end ' + name + ' passed 0.5 0.25');
}
`;
const test = (filter: string): Test => ({
  name: `a_test.${filter}`,
  suite: 'a_test',
  filter,
  argv: [process.execPath, '-e', SUITE, '--', `--gtest_filter=${filter}`],
  cwd: REPO_ROOT,
  env: { LEVEL: '2' },
  passes: [],
  slots: 1,
  isolated: false,
});

describe('a process of tests', () => {
  it('runs all it is asked for, with their environment and gtest flags', async () => {
    const result = await runProcess(['A.one', 'A.two'].map(test), {}, ['--gtest_shuffle']);
    expect([...result.ended]).toEqual([
      ['A.one', { outcome: 'passed', wall: 0.5, cpu: 0.25 }],
      ['A.two', { outcome: 'passed', wall: 0.5, cpu: 0.25 }],
    ]);
    expect(result).toMatchObject({ hung: false });
    expect(result.died).toBeUndefined();
    expect(outputOf(result.output, 'A.one')).toBe(
      '[ RUN      ] A.one\nflags --gtest_shuffle, LEVEL 2\n',
    );
  });

  it('says which test it died in, and which had ended', async () => {
    const result = await runProcess(['A.one', 'A.dies', 'A.two'].map(test));
    expect(result).toMatchObject({ open: 'A.dies', died: 'exit 3', hung: false });
    expect([...result.ended.keys()]).toEqual(['A.one']);
  });

  it('is stopped when no test begins or ends for too long, and says which one hangs', async () => {
    const result = await runProcess(['A.one', 'A.hangs'].map(test), {}, [], 1.5);
    expect(result).toMatchObject({ open: 'A.hangs', hung: true });
    expect([...result.ended.keys()]).toEqual(['A.one']);
    expect(result.wall).toBeLessThan(30);
  });

  it('refuses a record that is not one test after the other', () => {
    expect(parseRecord('').ended.size).toBe(0);
    expect(parseRecord('begin A.t\nend A.t skipped 1.5 -\n').ended.get('A.t')).toEqual({
      outcome: 'skipped',
      wall: 1.5,
    });
    for (const bad of [
      'end A.t passed 1 1\n',
      'begin A.t\nbegin A.u\n',
      'begin A.t\nend A.t\n',
      'begin A.t\nend A.t broken 1 1\n',
      'begin A.t\nend A.t passed 1\n',
    ])
      expect(() => parseRecord(bad)).toThrow('test_record.cpp');
  });

  it('is told where to record by the variable the suites read', () => {
    const recorder = readFileSync(join(REPO_ROOT, 'tests/support/test_record.cpp'), 'utf8');
    expect(recorder).toContain('getenv("ULSP_TEST_RECORD")');
    expect(recorder).toContain('unsetenv("ULSP_TEST_RECORD")');
  });
});

import { describe, expect, it } from 'bun:test';

import { parseArgs, UsageError } from './cli.ts';

const spec = { usage: 'x', about: '', switches: ['--check'], valued: ['--tag'], args: [0, 1] };
const parse = (...argv: string[]) => parseArgs(argv, spec as Parameters<typeof parseArgs>[1]);

describe('parseArgs', () => {
  it('sorts plain arguments, switches and values', () => {
    expect(parse('a', '--check', '--tag', '-v1')).toEqual({
      args: ['a'],
      switches: new Set(['--check']),
      values: { '--tag': '-v1' },
    });
  });

  it('refuses what the script would otherwise have ignored', () => {
    for (const [argv, message] of [
      [['--chekc'], 'unknown flag --chekc'],
      [['-x'], 'unknown flag -x'],
      [['--tag'], '--tag needs a value'],
      [['a', 'b'], "unexpected argument 'b'"],
    ] as const)
      expect(() => parse(...argv)).toThrow(new UsageError(message));
    expect(() => parseArgs([], { ...spec, args: [1, 1] })).toThrow('an argument is missing');
  });
});

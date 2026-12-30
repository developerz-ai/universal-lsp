import { describe, expect, it } from 'bun:test';

import { literalStart, unreadable } from './ctest-regex.ts';

describe('a regex that ctest reads otherwise', () => {
  it('is told by its part, and by what to write instead', () => {
    for (const [regex, part, fix] of [
      ['engine_\\w+', '\\w', 'write [A-Za-z0-9_]'],
      ['Seeds/\\d', '\\d', 'write [0-9]'],
      ['\\bPool\\b', '\\b', 'write (^|[./_]) and (\\.|$)'],
      ['(a)\\1', '\\1', 'write 1'],
      ['Pool\\', '\\', 'write \\\\ for a backslash'],
      ['^(?:engine|analysis)_', '(?:', 'write ('],
      ['^(?!engine)', '(?!', 'ctest looks neither ahead nor behind: select a little more'],
      ['(?<=Pool)\\.', '(?<=', 'ctest looks neither ahead nor behind: select a little more'],
      ['[[:alpha:]]+', '[:alpha:]', 'write them out, as [A-Za-z]'],
      ['x[\\w.]', '[\\w.]', 'write the character without one'],
      ['a{2,3}b', '{2,3}', 'write out what repeats, xx for x{2}: no test has a brace in its name'],
      ['Pool.*?Stops', '*?', 'write *'],
      ['*Pool', '*', 'write \\*, or drop it'],
      ['(Pool', '(', 'close it with )'],
      ['Pool)', ')', 'write \\)'],
      ['[Pool', '[Pool', 'close it with ]'],
    ] as const) {
      const said = unreadable(regex);
      expect(said).toStartWith(`ctest reads '${part}' in '${regex}' as `);
      expect(said).toEndWith(` Fix: ${fix}`);
    }
  });

  it('is none of what both read alike', () => {
    for (const regex of [
      '^(engine_mcp|engine_index)\\.',
      'Clients/LspReplay\\.Answers/[0-9]+$',
      '[^.]*\\.(A|B)?',
      '[]x][^]y]',
      'a\\/b\\-c',
      '\\(\\{\\[',
      'Pool',
      '',
    ])
      expect({ regex, said: unreadable(regex) }).toEqual({ regex, said: undefined });
  });
});

describe('what a regex of one branch begins with', () => {
  it('is read through the groups that are always there', () => {
    for (const [branch, start] of [
      ['^engine_mcp', 'engine_mcp'],
      ['^(engine_mcp)\\.', 'engine_mcp.'],
      ['(^engine_mcp)', 'engine_mcp'],
      ['^((engine)_mcp)\\.Tools[A-Z]', 'engine_mcp.Tools'],
      ['^engine_.*test', 'engine_'],
      ['^engine_(mcp)?_x', 'engine_'],
      ['^engine_(mcp)+_x', 'engine_mcp'],
      ['^engine+_', 'engine'],
      ['^(engine)_(mcp|lsp)', 'engine_'],
      ['^engines?_', 'engine'],
      ['^engine_mcp$', 'engine_mcp'],
      ['^[ea]ngine', ''],
    ] as const)
      expect({ branch, start: literalStart(branch) }).toEqual({ branch, start });
  });

  it('is nothing where it may stand anywhere', () => {
    for (const branch of ['engine_mcp', '(engine)', '.*engine'])
      expect(literalStart(branch)).toBeUndefined();
  });
});

import { describe, expect, it } from 'bun:test';
import { join } from 'node:path';

import { run } from './cmd.ts';
import { ctestPattern, literalStart, unreadable } from './ctest-regex.ts';
import { scratchDir } from './scratch.ts';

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
      ['[z-a]_test', 'z-a', 'write each range from its lower end, and a - last'],
      ['[a-c-e]', 'a-c', 'write each range from its lower end, and a - last'],
      ['(_?a*)+x', '(_?a*)+', 'drop the +, or what lets the group be empty'],
      ['Pool$*', '*', 'write \\*, or drop it'],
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
      '[a-c-][-a]',
      '(a*)?(b|)',
      'a\\/b\\-c',
      '\\(\\{\\[',
      'Pool',
      '',
    ])
      expect({ regex, said: unreadable(regex) }).toEqual({ regex, said: undefined });
  });
});

describe('a regex in JavaScript', () => {
  it('takes a ] that comes first in a set for a character, as ctest', () => {
    // JavaScript has `[]` for a set of nothing and `[^]` for one of everything.
    expect(ctestPattern('^[]a]_test').test('a_test')).toBe(true);
    expect(ctestPattern('^[^]a]_test$').test('a_test')).toBe(false);
    expect(ctestPattern('^[^]a]_test$').test('b_test')).toBe(true);
    // And a `.` for any character, a new line too: a test may be asked for what it prints.
    expect(ctestPattern('^a.b$').test('a\nb')).toBe(true);
    expect(() => ctestPattern('(a')).toThrow(
      "ctest reads '(' in '(a' as a group that nothing ends",
    );
  });

  it('matches bytes, as ctest: an é is two of them', () => {
    for (const [regex, matched, not] of [
      ['^..$', 'é', 'e'],
      ['^...$', '€', 'é'],
      ['^....$', '😀', '€'],
      ['é', 'café', 'cafe'],
      // The set has both bytes of it, and the repeat is of the last one.
      ['^[é]+$', 'éé', 'e'],
      ['^é+$', 'é', 'éé'],
    ] as const)
      expect({
        regex,
        matched: ctestPattern(regex).test(matched),
        not: ctestPattern(regex).test(not),
      }).toEqual({ regex, matched: true, not: false });
    expect(() => ctestPattern('(é')).toThrow("ctest reads '(' in '(é' as");
    expect(() => ctestPattern('[é')).toThrow("ctest reads '[é' in '[é' as a set");
  });

  it('takes what is a typing error on the command line for what CMake reads in a property', () => {
    for (const [regex, matched, not] of [
      ['value{2}', 'a value{2}', 'valuee'],
      ['^{2}$', '{2}', ''],
      ['\\w+$', 'ww', 'a'],
      ['^[\\d]$', '\\', '0'],
      ['^[a-c-e]$', 'd', '-'],
      ['^[[:alpha:]]$', 'p]', 'b'],
      ['^?b', 'ab', 'a'],
    ] as const)
      expect({
        regex,
        matched: ctestPattern(regex).test(matched),
        not: ctestPattern(regex).test(not),
      }).toEqual({ regex, matched: true, not: false });
  });

  it('matches what CMake matches, and begins as is said of it, whatever the regex', async () => {
    // Of these pieces, by a sequence that is the same each time.
    const pieces = [
      'a',
      'b',
      '_',
      '\\.',
      '.',
      '^',
      '$',
      '|',
      '(',
      ')',
      '*',
      '+',
      '?',
      '[]a]',
      '[^]b]',
    ];
    pieces.push('[a_]', '[^_a-b]', '[b-]', '(^a)?', '(a|b_)', '(^b|a)', '^', 'a', '_');
    // What nobody means who types it, and a property of a test may.
    pieces.push('{', '{2}', '\\b', '[\\.]', '[.-_-b]', '[[:a:]', '^?');
    pieces.push('é', '[é]', '[^€]');
    let state = 7;
    const next = (below: number) => {
      state = (state * 48271) % 2147483647;
      return state % below;
    };
    const made = Array.from({ length: 4000 }, () =>
      Array.from({ length: 1 + next(7) }, () => pieces[next(pieces.length)]).join(''),
    );
    const compiles = (regex: string) => {
      try {
        return ctestPattern(regex) instanceof RegExp;
      } catch {
        return false;
      }
    };
    const regexes = [...new Set(made)].filter(compiles);
    expect(regexes.length).toBeGreaterThan(1000);
    const names = ['a', 'b_', 'a_b.a', 'ab', '_ba', 'aa.b', ']a', 'b-', '.', '__a'];
    names.push('a{2}', '{', 'b\\', ':', '[a', 'é', 'aé', '€');

    using scratch = scratchDir('ulsp-ctest-regex-');
    const script = join(scratch.dir, 'match.cmake');
    const asks = (regex: string) =>
      names.map(
        (name) =>
          `if([==[${name}]==] MATCHES [==[${regex}]==])\nstring(APPEND said 1)\nelse()\nstring(APPEND said 0)\nendif()\n`,
      );
    await Bun.write(
      script,
      `cmake_minimum_required(VERSION 3.20)\n${regexes
        .map((regex) => `set(said "")\n${asks(regex).join('')}message("\${said}")\n`)
        .join('')}`,
    );
    const done = await run(['cmake', '-P', script]);
    // CMake stops at one that it does not compile: then it is none that it compiles.
    const said = done.stderr.trim().split('\n');
    expect({ code: done.code, stopped: regexes[said.length] ?? 'nowhere' }).toEqual({
      code: 0,
      stopped: 'nowhere',
    });
    const wrong = regexes.flatMap((regex, i) => {
      const pattern = ctestPattern(regex);
      const start = regex.includes('|') ? undefined : literalStart(regex);
      const here = names.map((name) => (pattern.test(name) ? '1' : '0')).join('');
      const others = names.filter(
        (name, n) => said[i]?.[n] === '1' && !name.startsWith(start ?? ''),
      );
      return here === said[i] && others.length === 0
        ? []
        : [{ regex, here, cmake: said[i], start, others }];
    });
    expect(wrong).toEqual([]);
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
      ['(^engine)+_mcp', 'engine'],
      ['^engine_[]a]', 'engine_'],
    ] as const)
      expect({ branch, start: literalStart(branch) }).toEqual({ branch, start });
  });

  it('is nothing where it may stand anywhere', () => {
    for (const branch of ['engine_mcp', '(engine)', '.*engine', '(^missing)?a_test', '(^a)*b'])
      expect(literalStart(branch)).toBeUndefined();
  });
});

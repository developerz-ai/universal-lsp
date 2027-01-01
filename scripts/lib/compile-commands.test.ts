import { describe, expect, it } from 'bun:test';

import { argvOf, shellWords, windowsWords } from './compile-commands.ts';

describe('shellWords', () => {
  it('splits words exactly as a POSIX shell', () => {
    expect(shellWords(`cc -DNOTE=a\\ b '-DQ=x y' "-I/a b" x"y"'z'`)).toEqual([
      'cc',
      '-DNOTE=a b',
      '-DQ=x y',
      '-I/a b',
      'xyz',
    ]);
    // Inside "…", a backslash escapes only $ ` " \ and newline; elsewhere it stays.
    expect(
      shellWords(String.raw`"g\o.h" "a\"b" "c\\d" "e\$f" "l\
m"`),
    ).toEqual([String.raw`g\o.h`, 'a"b', String.raw`c\d`, 'e$f', 'lm']);
    // A bare backslash-newline joins lines and starts no word.
    expect(shellWords('cc -include \\\n  /b/p.h -c')).toEqual(['cc', '-include', '/b/p.h', '-c']);
    // Only blanks and newlines separate words: U+00A0 is part of one.
    expect(shellWords('cc -I/a b\t-c\nx')).toEqual(['cc', '-I/a b', '-c', 'x']);
  });
});

describe('windowsWords', () => {
  it('splits words as a program on Windows does: a backslash is one, but before a quote', () => {
    expect(
      windowsWords(
        String.raw`C:\PROGRA~1\bin\CLANG_~1.EXE -DV=\"1.2\" "-IC:\a b\\" -o x\a.obj  -c D:/a/x.cpp ""`,
      ),
    ).toEqual([
      String.raw`C:\PROGRA~1\bin\CLANG_~1.EXE`,
      '-DV="1.2"',
      '-IC:\\a b\\',
      '-o',
      String.raw`x\a.obj`,
      '-c',
      'D:/a/x.cpp',
      '',
    ]);
  });
});

it('takes two quotes in quotes for one on Windows, and outside of them for nothing', () => {
  expect(windowsWords('cl /DNAME="a""b" x""y "" "a b""" """a b" z')).toEqual([
    'cl',
    '/DNAME=a"b',
    'xy',
    '',
    'a b"',
    '"a b',
    'z',
  ]);
});

describe('argvOf', () => {
  it('takes `arguments` as they are, else splits `command`', () => {
    expect(argvOf({ directory: '/b', file: 'a', arguments: ['cc', 'a b'], command: 'x' })).toEqual([
      'cc',
      'a b',
    ]);
    expect(argvOf({ directory: '/b', file: 'a', command: 'cc "a b"' })).toEqual(['cc', 'a b']);
  });
});

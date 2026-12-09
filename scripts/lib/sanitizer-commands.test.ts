import { describe, expect, it } from 'bun:test';

import { auditCompileCommands, type CompileCommand, shellWords } from './sanitizer-commands.ts';

const SAN = '-fsanitize=address,undefined -fno-sanitize-recover=all';
const scanner = (id: string, flags = `-include/b/generated/scanner_prototypes/${id}.h ${SAN}`) => ({
  directory: '/b',
  file: `/deps/grammar-${id}/src/scanner.c`,
  command:
    `/usr/bin/clang -I/deps/src -g ${flags} ` +
    `-o CMakeFiles/ts_grammar_${id}_scanner.dir/deps/src/scanner.c.o -c /deps/grammar-${id}/src/scanner.c`,
});
const tu = (file: string, flags = SAN, compiler = '/usr/bin/clang++') => ({
  directory: '/b',
  file,
  command: `${compiler} -std=c++20 ${flags} -c ${file}`,
});
const healthy = (): CompileCommand[] => [
  scanner('cpp'),
  scanner('ruby'),
  tu('/r/engine/a.cpp'),
  // A grammar's generated parser is built without sanitizers: not a suppression.
  { directory: '/b', file: '/deps/grammar-cpp/src/parser.c', command: '/usr/bin/clang -c x.c' },
];

describe('asan compile commands', () => {
  it('passes clang TUs that keep UBSan, scanners force-including their prototype', () => {
    expect(auditCompileCommands(healthy())).toEqual([]);
  });

  it('reads the arguments form too', () => {
    const args = healthy().map(({ command, ...rest }) => ({
      ...rest,
      arguments: command.split(' '),
    }));
    expect(auditCompileCommands(args)).toEqual([]);
  });

  it('flags every -fno-sanitize group that holds function', () => {
    for (const flag of [
      '-fno-sanitize=function',
      '-fno-sanitize=vptr,function',
      '-fno-sanitize=undefined',
      '-fno-sanitize=all',
    ]) {
      const problems = auditCompileCommands([...healthy(), tu('/r/x.cpp', `${SAN} ${flag}`)]);
      expect(problems).toHaveLength(1);
      expect(problems[0]).toContain('/r/x.cpp');
      expect(problems[0]).toContain(flag);
    }
    const unrelated = `${SAN} -fno-sanitize=alignment -fno-sanitize-recover=undefined`;
    expect(auditCompileCommands([...healthy(), tu('/r/x.cpp', unrelated)])).toEqual([]);
  });

  it('flags a TU that is not built by clang', () => {
    const problems = auditCompileCommands([...healthy(), tu('/r/x.cpp', SAN, '/usr/bin/g++')]);
    expect(problems).toHaveLength(1);
    expect(problems[0]).toContain('clang');
  });

  it('flags a scanner without its forced prototype or without UBSan', () => {
    const bare = auditCompileCommands([...healthy(), scanner('go', SAN)]);
    expect(bare).toHaveLength(1);
    expect(bare[0]).toContain('scanner_prototypes');
    const other = auditCompileCommands([
      ...healthy(),
      scanner('go', `-include/b/generated/scanner_prototypes/ruby.h ${SAN}`),
    ]);
    expect(other).toHaveLength(1);
    const unsanitized = auditCompileCommands([
      ...healthy(),
      scanner('go', '-include/b/generated/scanner_prototypes/go.h'),
    ]);
    expect(unsanitized).toHaveLength(1);
    expect(unsanitized[0]).toContain('-fsanitize');
  });

  it('flags a scanner TU outside a ts_grammar_<id>_scanner target', () => {
    const stray = { ...tu('/deps/x/src/scanner.c'), command: `/usr/bin/clang ${SAN} -c scanner.c` };
    const problems = auditCompileCommands([...healthy(), stray]);
    expect(problems).toHaveLength(1);
    expect(problems[0]).toContain('ts_grammar_<id>_scanner');
  });

  it('accepts the split `-include <path>` spelling', () => {
    const split = scanner('go', `-include /b/generated/scanner_prototypes/go.h ${SAN}`);
    expect(auditCompileCommands([...healthy(), split])).toEqual([]);
  });

  it('reads `command` as the shell does: a quoted path with spaces is one argument', () => {
    const spaced = {
      directory: '/my repo/b',
      file: '/deps/grammar-go/src/scanner.c',
      command:
        `"/opt/my tools/clang" "-include/my repo/b/generated/scanner_prototypes/go.h" ${SAN} ` +
        `-DNOTE=a\\ b '-DQ=x y' -o "CMakeFiles/ts_grammar_go_scanner.dir/my src/scanner.c.o" ` +
        '-c /deps/grammar-go/src/scanner.c',
    };
    expect(auditCompileCommands([...healthy(), spaced])).toEqual([]);
  });

  it('fails a database with no scanner at all: a check that matches nothing is no check', () => {
    expect(auditCompileCommands([tu('/r/a.cpp')])).toEqual([
      expect.stringContaining('no grammar scanner'),
    ]);
  });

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

  it("does not read `g\\o.h` as the go scanner's prototype", () => {
    const wrong = scanner('go', String.raw`"-include/b/generated/scanner_prototypes/g\o.h" ${SAN}`);
    expect(auditCompileCommands([...healthy(), wrong])).toHaveLength(1);
  });
});

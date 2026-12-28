import { describe, expect, it } from 'bun:test';

import { filesRead, withPathsOf } from './parse-flags.ts';

describe('the flags of a source no build knows yet', () => {
  it("are one neighbour's, and what those of the others name that it does not", () => {
    const own = ['c++', '-DA=1', '-I/a', '-isystem', '/s', '-Wall'];
    const others = [
      ['c++', '-DA=2', '-DB', '-I/a', '-I/b', '-isystem', '/s', '-isystem', '/t', '-O2'],
      ['c++', '-DB=3', '-I/b', '-isystem', '/t'],
    ];
    expect(withPathsOf(own, others)).toEqual([...own, '-DB', '-I/b', '-isystem', '/t']);
  });
});

describe('the files a compiler says it read', () => {
  it('are paths, whatever make has to escape in them', () => {
    const rule = 'a.o: /w/a.cpp \\\n  ../my\\ dir/b.hpp \\\n /w/c$$d\\#e.hpp\n';
    expect(filesRead(rule, '/w/b')).toEqual(['/w/a.cpp', '/w/my dir/b.hpp', '/w/c$d#e.hpp']);
    expect(filesRead('a.o:', '/w')).toEqual([]);
  });
});

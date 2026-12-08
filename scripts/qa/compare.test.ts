import { describe, expect, it } from 'bun:test';

import { compare, fromCodegraph, fromUlsp, parseCodegraph, shortName } from './compare.ts';

describe('shortName', () => {
  it('meets both naming styles at the last segment', () => {
    expect(shortName('ulsp::cli::Session::Session')).toBe('Session');
    expect(shortName('Foo.bar')).toBe('bar');
    expect(shortName('A#b')).toBe('b');
    expect(shortName('plain')).toBe('plain');
  });
});

describe('reached sets', () => {
  const ulspRelations = {
    incoming: [
      { path: 'cli.cpp', kind: 'function', name: 'run' },
      { path: 'cli.cpp', kind: 'file' },
      { path: 'session.hpp', kind: 'class', name: 'Session' },
    ],
    outgoing: [{ path: 'log.hpp', kind: 'class', name: 'core::Logger' }],
  };
  const cgCallers = {
    callers: [
      { name: 'run', kind: 'function', filePath: 'cli.cpp' },
      { name: 'Handler', kind: 'type_alias', filePath: 'cli.cpp' },
    ],
  };

  it('keys symbols by path#short name, counts file entries only as files, drops the subject', () => {
    const ours = fromUlsp('callers', ulspRelations, 'session.hpp#Session');
    expect([...ours.symbols]).toEqual(['cli.cpp#run']);
    expect([...ours.files].sort()).toEqual(['cli.cpp', 'session.hpp']);
    expect([...fromUlsp('callees', ulspRelations).symbols]).toEqual(['log.hpp#Logger']);
  });

  it('reads codegraph callers / impact / query shapes', () => {
    expect([...fromCodegraph('callers', cgCallers).symbols]).toEqual([
      'cli.cpp#run',
      'cli.cpp#Handler',
    ]);
    const impact = { affected: [{ name: 'x', filePath: 'a.ts' }] };
    expect([...fromCodegraph('impact', impact).symbols]).toEqual(['a.ts#x']);
    const query = [{ node: { name: 'q', filePath: 'b.ts', kind: 'function' }, score: 1 }];
    expect([...fromCodegraph('search', query).symbols]).toEqual(['b.ts#q']);
    expect(fromCodegraph('callers', null).symbols.size).toBe(0);
  });

  it('compares both granularities and lists each side for triage', () => {
    const c = compare(
      fromUlsp('callers', ulspRelations, 'session.hpp#Session'),
      fromCodegraph('callers', cgCallers),
    );
    expect(c.symbolJaccard).toBeCloseTo(0.5);
    expect(c.fileJaccard).toBeCloseTo(0.5);
    expect(c.oursOnly).toEqual([]);
    expect(c.theirsOnly).toEqual(['cli.cpp#Handler']);
  });
});

describe('parseCodegraph', () => {
  it('tolerates a banner before the JSON and a not-found line', () => {
    expect(parseCodegraph('note\n{"a":1}')).toEqual({ a: 1 });
    expect(parseCodegraph('ℹ Symbol "x" not found')).toBeNull();
    expect(parseCodegraph('[1, 2]')).toEqual([1, 2]);
  });
});

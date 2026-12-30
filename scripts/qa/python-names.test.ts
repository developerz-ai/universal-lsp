import { describe, expect, it } from 'bun:test';

import { declaring, edgesOf, judged, worldOf } from './python-names.ts';

describe('the projects of bin/qa python-names', () => {
  it('are the same for a number and a seed, and others for another', () => {
    expect(worldOf(7, 3)).toEqual(worldOf(7, 3));
    expect(worldOf(8, 3)).not.toEqual(worldOf(7, 3));
    expect(worldOf(7, 4)).not.toEqual(worldOf(7, 3));
  });

  it('say in each definition where it stands', () => {
    for (let n = 0; n < 200; n++)
      for (const [path, text] of Object.entries(worldOf(n, 1))) {
        const lines = text.split('\n');
        for (const [at, line] of lines.entries()) {
          const said = /return "(w\d+\/.*):(\d+)"$/.exec(line);
          if (!said) continue;
          expect(said[1]).toBe(`w${n}/${path}`);
          expect({ path, at, defined: lines[Number(said[2]) - 1] }).toMatchObject({
            defined: expect.stringMatching(/^\s*(def|class) /),
          });
        }
      }
  });

  // `import *` is an error of syntax there: Python would run nothing of the file, and say so nowhere.
  it('import by name in the body of a function', () => {
    const inside = Array.from({ length: 300 }, (_, n) => Object.values(worldOf(n, 1)))
      .flat()
      .flatMap((text) => [...text.matchAll(/^ {4}global (\w+)\n {4}(from .+ import .+)$/gm)]);
    expect(inside.length).toBeGreaterThan(50);
    expect(inside.filter(([, , line]) => line?.endsWith('*'))).toEqual([]);
  });

  it('have every kind of statement among them', () => {
    const all = Array.from({ length: 300 }, (_, n) => Object.values(worldOf(n, 1)).join('\n'));
    const text = all.join('\n');
    for (const form of [
      /^from \.a import \*$/m,
      /^from pkg import run\d+, a$/m,
      /^import kit\.run\d+$/m,
      /^import pkg as _whole\d+$/m,
      /got = pkg\.a\.run\d+\(\)$/m,
      /^import pkg\.a as run\d+$/m,
      /^ {4}from lib import run\d+$/m,
      /^__all__ = \["run\d+"\]$/m,
      /^__all__ \+= /m,
      /^run\d+: object$/m,
      /^ {4}global run\d+$/m,
      /^for run\d+ in /m,
      /^run\d+ = \(lambda: "w/m,
      /^run\d+ = None$/m,
      /^ {4}run\d+ = lambda: /m,
      /^ {4}run\d+ = _Stand\d+x\d+\(\)$/m,
      /^import pkg\.run\d+$/m,
      /got = pkg\.run\d+\._open\d+\(\)$/m,
    ])
      expect(text).toMatch(form);
  });
});

describe('what bin/qa python-names holds an index to', () => {
  const node = (id: number, name: string, path: string, line: number) =>
    JSON.stringify({ type: 'node', id, name, path, line });
  const edge = (from: number, to: number, kind: string, certain: boolean) =>
    JSON.stringify({ type: 'edge', from, to, kind, certain });

  it('reads the calls of a probe from an export, and no other edge', () => {
    const edges = edgesOf(
      [
        node(1, '_at0_7', 'w7/use.py', 4),
        node(2, 'run7', 'w7/pkg/a.py', 3),
        node(3, 'run7', 'w7/pkg/b.py', 9),
        node(4, 'helper', 'w7/use.py', 1),
        edge(1, 2, 'calls', true),
        edge(1, 3, 'calls_candidate', false),
        edge(1, 4, 'reads', true),
        edge(4, 2, 'calls', true),
        '',
      ].join('\n'),
    );
    expect([...edges].map(([probe, to]) => [probe, [...to]])).toEqual([
      [
        'w7/use.py _at0_7',
        [
          ['w7/pkg/a.py:3', true],
          ['w7/pkg/b.py:9', false],
        ],
      ],
    ]);
  });

  const asked = (reached: string[], said: Array<[string, boolean]>, probe = 'a _open0_7') => {
    const edges = new Map([[probe, new Map(said)]]);
    const { probes, ...rows } = judged({ [probe]: reached }, edges, new Set(['kit/a']));
    expect(probes).toBe(1);
    return Object.entries(rows)
      .filter(([, all]) => all.length > 0)
      .map(([what]) => what);
  };

  it('takes a certain edge as wrong where any run reached another', () => {
    expect(asked(['a:1'], [['a:1', true]])).toEqual([]);
    expect(asked(['a:1'], [['b:1', true]])).toEqual(['wrong']);
    expect(asked(['a:1', 'lib'], [['a:1', true]])).toEqual(['wrong']);
    expect(asked(['lib'], [['a:1', true]])).toEqual(['wrong']);
  });

  it('wants what a run reached listed, and none where only a library is', () => {
    expect(asked(['a:1'], [])).toEqual(['none']);
    expect(asked(['lib'], [])).toEqual([]);
    expect(asked(['a:1', 'b:1'], [['a:1', false]])).toEqual(['unlisted']);
    expect(asked(['a:1'], [['a:1', false]])).toEqual(['unproven']);
  });

  it('allows none for a member of a name that the file itself declares an object', () => {
    expect(asked(['a:1'], [], 'kit/a _open0_7')).toEqual(['declared']);
    expect(asked(['a:1'], [], 'kit/a _at0_7')).toEqual(['none']);
    expect(asked(['a:1'], [['b:1', true]], 'kit/a _open0_7')).toEqual(['wrong']);
    const files = {
      'a.py': 'run7: object\n',
      'b.py': 'go7: object\n',
      'c.py': '    run7: object\n',
    };
    expect(declaring(files)).toEqual(['a.py']);
  });
});

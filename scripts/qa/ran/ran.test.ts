import { describe, expect, it } from 'bun:test';

import { loadManifest } from '../corpus-manifest.ts';
import { type Answer, diffOf, scoreList } from './affected.ts';
import { merge, nameLine, spread } from './record.ts';
import {
  fromRanges,
  loadRanSets,
  type RanSet,
  stored,
  toRanges,
  unstored,
  validateRanSet,
} from './sets.ts';

const set = (over: Partial<RanSet> = {}): RanSet => ({
  name: 'till',
  repo: 'till@0123456789ab',
  functions: 2,
  files: ['test/a.rb', 'test/b.rb', 'test/c.rb'],
  methods: [{ at: 'lib/till.rb:3', name: 'close', ran: [0, 2] }],
  ...over,
});
const corpus = [{ name: 'till', commit: '0123456789abcdef' }] as Parameters<
  typeof validateRanSet
>[1];

describe('a recorded set', () => {
  it('is stored as ranges and read back as it was', () => {
    expect(toRanges([0, 1, 2, 5, 7, 8])).toBe('0-2 5 7-8');
    expect(fromRanges('0-2 5 7-8')).toEqual([0, 1, 2, 5, 7, 8]);
    expect(stored(set()).methods).toEqual({ 'lib/till.rb:3 close': '0 2' });
    expect(unstored(stored(set()))).toEqual(set());
  });

  it('refuses a range that is none', () => {
    for (const text of ['', '3-1', 'x']) expect(() => fromRanges(text)).toThrow('no range');
  });

  it('is refused for another commit, or with a test file that is not listed', () => {
    expect(validateRanSet(set(), corpus)).toEqual([]);
    expect(validateRanSet(set({ repo: 'till@ba9876543210' }), corpus)[0]).toContain('record it');
    const unlisted = [{ at: 'lib/till.rb:3', name: 'close', ran: [3] }];
    expect(validateRanSet(set({ methods: unlisted }), corpus)).toHaveLength(1);
    const nobody = [{ at: 'lib/till.rb:3', name: 'close', ran: [] }];
    expect(validateRanSet(set({ methods: nobody }), corpus)).toHaveLength(1);
  });

  it('holds for each one that is checked in', async () => {
    const sets = await loadRanSets([], (await loadManifest()).repos);
    expect(sets.length).toBeGreaterThan(0);
    for (const s of sets) expect(s.methods.length).toBeLessThanOrEqual(s.functions);
  });
});

describe('merge', () => {
  const lineOf = (_: string, line: number, name: string) => (name === 'made' ? undefined : line);

  it('has each function once, with every file that ran it, and the sources alone', () => {
    const { files, methods } = merge(
      [
        { test: 'test/b.rb', ran: [['lib/till.rb', 3, 'close']] },
        {
          test: 'test/a.rb',
          ran: [
            ['lib/till.rb', 3, 'close'],
            ['lib/till.rb', 9, 'made'],
            ['test/a.rb', 1, 'help'],
          ],
        },
        { test: 'test/b.rb', ran: [['lib/till.rb', 5, 'open']] }, // written in two parts
      ],
      /^lib\//,
      lineOf,
    );
    expect(files).toEqual(['test/a.rb', 'test/b.rb']);
    expect(methods).toEqual([
      { at: 'lib/till.rb:3', name: 'close', ran: [0, 1] },
      { at: 'lib/till.rb:5', name: 'open', ran: [1] },
    ]);
  });
});

describe('the line a name is on', () => {
  const decorated = (above: number) => [...Array(above).fill('@wraps'), 'def close(self):'];

  it('is that of the definition, below its decorators and not in the next one', () => {
    expect(nameLine(['', ...decorated(0)], 2, 'close')).toBe(2);
    expect(nameLine(decorated(10), 1, 'close')).toBe(11);
    expect(nameLine(decorated(11), 1, 'close')).toBeUndefined();
    expect(nameLine(['  def size=(n)'], 1, 'size=')).toBe(1);
  });

  it('is looked for in the lines it can be on, however long the file is', () => {
    let read = 0;
    const lines = new Proxy(Array<string>(5000).fill('x'), {
      get(all, key, self) {
        if (typeof key === 'string' && /^\d+$/.test(key)) read++;
        return Reflect.get(all, key, self);
      },
    });
    expect(nameLine(lines, 20, 'close')).toBeUndefined();
    expect(read).toBeLessThanOrEqual(22); // copied, then looked at
  });
});

describe('spread', () => {
  it('takes the same ones each time, from the first to the last part', () => {
    const all = Array.from({ length: 10 }, (_, i) => i);
    expect(spread(all, 5)).toEqual([0, 2, 4, 6, 8]);
    expect(spread(all, 20)).toEqual(all);
  });
});

describe('scoreList', () => {
  const answer = (truth: string[], given: string[]): Answer => ({
    at: 'lib/till.rb:3',
    name: 'close',
    truth,
    given: { affected: given, 'affected --sure': [], impact: [], 'impact + possible': [] },
  });

  it('counts tests that run the function, tests that do not, and functions left short', () => {
    const answers = [answer(['a', 'b'], ['a', 'b', 'c', 'd']), answer(['a', 'b'], ['a'])];
    expect(scoreList(answers, 'affected')).toEqual({
      list: 'affected',
      functions: 2,
      short: 1,
      recall: 3 / 4,
      precision: 3 / 5,
      length: 2.5,
    });
  });

  it('calls an empty list precise, and not complete', () => {
    const score = scoreList([answer(['a'], [])], 'affected');
    expect([score.recall, score.precision, score.short]).toEqual([0, 1, 1]);
  });
});

it('asks with a diff of the line the function is on', () => {
  expect(diffOf('lib/till.rb', 3, '  def close')).toBe(
    '--- a/lib/till.rb\n+++ b/lib/till.rb\n@@ -3,1 +3,1 @@\n-  def close \n+  def close\n',
  );
});

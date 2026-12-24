import { expect, it } from 'bun:test';

import { commonName, questionsOf } from './questions.ts';

const texts = (n: number, word: string, rest = 'nothing') =>
  Array.from({ length: 100 }, (_, i) => (i < n ? `let ${word} = 1;` : rest));

it('takes the name that one file in ten writes, as a word of its own', () => {
  const all = [...texts(40, 'often'), ...texts(21, 'record', 'records'), ...texts(1, 'rare')];
  // 300 files: 30 is one in ten. `records` is another word.
  expect(commonName(all, ['often', 'record', 'rare', 'absent'])).toBe('record');
  expect(commonName(all, ['often', 'rare'])).toBe('often');
});

it('counts a file once, however often it writes the name', () => {
  const all = [...texts(10, 'many many many'), ...texts(3, 'few')];
  expect(commonName(all, ['few', 'many'])).toBe('many');
});

it('has none where no file writes any', () => {
  expect(commonName(['a b'], ['c'])).toBeNull();
  expect(commonName([], ['c'])).toBeNull();
});

it('asks every tool about each name, and names it where the answer depends on it', () => {
  const string = { type: 'string' };
  const tools = [
    { name: 'explore', inputSchema: { properties: { query: string }, required: ['query'] } },
    { name: 'relations', inputSchema: { properties: { handle: string }, required: ['handle'] } },
    { name: 'map', inputSchema: {} },
  ];
  const rare = { symbols: ['code_words'], files: [] };
  const often = { symbols: ['record', 'code_words'], handles: ['#f78c13'], files: [] };
  expect(questionsOf(tools, [rare, often])).toEqual([
    { tool: 'explore', args: { query: 'code_words' }, label: 'explore code_words' },
    { tool: 'relations', args: { handle: 'code_words' }, label: 'relations code_words' },
    { tool: 'map', args: {}, label: 'map' },
    { tool: 'explore', args: { query: 'record' }, label: 'explore record' },
    { tool: 'relations', args: { handle: '#f78c13' }, label: 'relations record' },
    { tool: 'map', args: {}, label: 'map' },
  ]);
});

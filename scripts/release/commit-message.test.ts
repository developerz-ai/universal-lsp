import { expect, it } from 'bun:test';

import { releaseMessages, unparsed } from './commit-message.ts';

// The line that made release-please drop #391's squash commit: a `(` left open.
const DROPPED = [
  'Guard: no `LanguageRegistry::builtin()`,',
  '`official_language(`, `find_official_row` outside an allowlist',
  '(definitions; the two bases).',
].join('\n');

it('refuses a body release-please would drop, naming the line', () => {
  const [problem, ...rest] = unparsed('feat: batch 2', `Batch 2.\n\n${DROPPED}`);
  expect(rest).toEqual([]);
  expect(problem).toContain('would drop it from the changelog');
  expect(problem).toContain('line 6: `official_language(`');
});

it('passes a title alone, and a body that parses', () => {
  expect(unparsed('fix(gate): size every pool', '')).toEqual([]);
  expect(unparsed('feat: x', 'Closes #12.\n\nA paragraph (closed) here.')).toEqual([]);
});

it('reads an override instead of the body, line by line as release-please does', () => {
  const body = `${DROPPED}\n\nBEGIN_COMMIT_OVERRIDE\nfeat: a\n\nfix(b): c\nEND_COMMIT_OVERRIDE\n`;
  expect(releaseMessages('feat: batch', body)).toEqual(['feat: a', 'fix(b): c']);
  expect(unparsed('feat: batch', body)).toEqual([]);
  expect(
    unparsed('feat: batch', 'BEGIN_COMMIT_OVERRIDE\nfeat(x: y\nEND_COMMIT_OVERRIDE'),
  ).toHaveLength(1);
});

it('splits where a paragraph opens with a type, and keeps nested commits apart', () => {
  expect(releaseMessages('feat: a', 'Body.\n\nfix: b\n\nMore.')).toEqual([
    'feat: a\n\nBody.',
    'fix: b\n\nMore.',
  ]);
  expect(
    releaseMessages('feat: a', 'x\nBEGIN_NESTED_COMMIT\nfix: n\nEND_NESTED_COMMIT\ny'),
  ).toEqual(['feat: a\n\nx\n\ny', '\nfix: n\n']);
});

// release-please 17.6.0's splitMessages splits on `type(scope)?: ` only: a paragraph opening
// with `fix!:` or `fix(api)!:` stays in the body of the commit before it. So does it here;
// splitting it off would validate a message release-please never parses.
it('keeps a breaking header in the body before it, as release-please does', () => {
  expect(releaseMessages('feat: first', 'Notes.\n\nfix(api)!: remove a field')).toEqual([
    'feat: first\n\nNotes.\n\nfix(api)!: remove a field',
  ]);
  expect(releaseMessages('feat: first', 'Notes.\n\nfix!: remove a field')).toEqual([
    'feat: first\n\nNotes.\n\nfix!: remove a field',
  ]);
});

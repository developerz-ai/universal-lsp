import { expect, it } from 'bun:test';
import { parseConventionalCommits } from 'release-please/build/src/commit';

import {
  breakingCommits,
  lostBreaking,
  mentions,
  releaseMessages,
  unparsed,
} from './commit-message.ts';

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

// The port against the real one, which is what writes the changelog: what it drops is refused here, and
// what it keeps is as many commits.
it('takes and refuses what the release-please in the lockfile does', () => {
  const quiet = () => {};
  const logger = { error: quiet, warn: quiet, info: quiet, debug: quiet, trace: quiet };
  for (const [title, body] of [
    ['feat: batch 2', `Batch 2.\n\n${DROPPED}`],
    ['feat: x', 'Closes #12.\n\nA paragraph (closed) here.'],
    [
      'feat: batch',
      `${DROPPED}\n\nBEGIN_COMMIT_OVERRIDE\nfeat: a\n\nfix(b): c\nEND_COMMIT_OVERRIDE\n`,
    ],
    ['feat: a', 'Body.\n\nfix: b\n\nMore.\n\nfix(c: d'],
    ['feat: a', 'x\nBEGIN_NESTED_COMMIT\nfix: n\nEND_NESTED_COMMIT\ny'],
  ] as const) {
    // It reads an override from the body of the pull request, and all else from the commit.
    const message = `${title}\n\n${body}`;
    const pullRequest = {
      number: 1,
      title,
      body,
      baseBranchName: '',
      headBranchName: '',
      labels: [],
      files: [],
    };
    const kept = parseConventionalCommits([{ sha: 'a', message, files: [], pullRequest }], logger);
    const here = releaseMessages(title, body).length - unparsed(title, body).length;
    expect({ title, body, kept: kept.length }).toEqual({ title, body, kept: here });
  }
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

// release-please 17.6.0 keeps one note a commit (toConventionalChangelogFormat, `breaking`): of
// footers in one block the last, of footers a paragraph each the first. The others are in no
// changelog, and nothing says so.
it('refuses a second breaking change in one commit, which the changelog would lose', () => {
  for (const between of ['\n', '\n\n', '\nmore of it\n\n'])
    expect(
      lostBreaking('feat!: a', `Body.\n\nBREAKING CHANGE: one${between}BREAKING CHANGE: two`),
    ).toEqual([expect.stringContaining('"feat!: a" has 2')]);
  expect(lostBreaking('feat: a', 'BREAKING CHANGE: one\nBREAKING-CHANGE: two')).toHaveLength(1);
});

it('accepts a breaking change for each commit of the body, and one with a list', () => {
  const body = 'Body.\n\nfeat(a): x\n\nBREAKING CHANGE: one\n\nfix: y\n\nBREAKING CHANGE: two';
  expect(lostBreaking('feat: a', body)).toEqual([]);
  expect(lostBreaking('feat!: a', 'BREAKING CHANGE: these\n- one\n- two')).toEqual([]);
  expect(lostBreaking('feat!: a', 'No BREAKING CHANGE: one, said in a sentence.')).toEqual([]);
});

// release-please 17.6.1 writes `[@name](https://github.com/name)` for it, inside the backticks too.
it('refuses a changelog line that would link to a user of GitHub', () => {
  for (const [title, body, name] of [
    ['fix(ruby): renaming `@name` writes its reader', '', '@name'],
    ['feat: x', 'Body.\n\nfix(python): `@property` has a type', '@property'],
    ['feat: x', 'BEGIN_COMMIT_OVERRIDE\nperf: @some-one asked\nEND_COMMIT_OVERRIDE', '@some-one'],
    // Breaking, a hidden type has its line too.
    ['chore!: the `@v4` of an action', '', '@v4'],
    ['feat: x', 'BREAKING CHANGE: ask @someone\nof us', '@someone'],
    ['feat: x', 'BREAKING CHANGE: `a`, @someone, `b`', '@someone'],
  ] as const) {
    const problems = mentions(title, body);
    expect({ title, body, problems }).toEqual({
      title,
      body,
      problems: [expect.stringContaining(`${name} would be a link to a user of GitHub`)],
    });
  }
});

it('accepts an @ that no line of the changelog links', () => {
  for (const [title, body] of [
    // The changelog's own rule leaves out what has a slash, and asks for a lower-case letter.
    ['fix: `@acme/source` and @Override', ''],
    ['fix: a renamed variable keeps its @', 'It was `@name`, said by @someone.'],
    ['chore: pin actions to @v4', ''],
    ['feat: mail to someone@example.com', 'Co-Authored-By: x <x@example.com>'],
    ['feat: x', 'BREAKING CHANGE: `@name` is refused\n\nReviewed-by: @someone'],
    ['feat: x', 'BREAKING CHANGE: use ``@name`` or `` `@name` `` instead'],
  ] as const)
    expect({ title, problems: mentions(title, body) }).toEqual({ title, problems: [] });
});

it("writes a branch's breaking commits as the commits of a pull request's body", () => {
  const written = breakingCommits([
    'feat(cli)!: one parser\n\nWhy.\n\nBREAKING CHANGE: an option given\ntwice is refused.\n\nCo-Authored-By: x',
    'fix: nothing broke',
    // No footer: its subject is what a changelog says.
    'refactor!: one list',
    'feat: quiet\n\nBREAKING CHANGE: a default moved\nReviewed-by: y',
  ]);
  expect(written).toEqual([
    'feat(cli): one parser\n\nBREAKING CHANGE: an option given\ntwice is refused.',
    'refactor: one list\n\nBREAKING CHANGE: one list',
    'feat: quiet\n\nBREAKING CHANGE: a default moved',
  ]);
  const body = `A body.\n\n${written.join('\n\n')}`;
  expect(releaseMessages('feat!: 1.0', body)).toEqual(['feat!: 1.0\n\nA body.', ...written]);
  expect([...unparsed('feat!: 1.0', body), ...lostBreaking('feat!: 1.0', body)]).toEqual([]);
});

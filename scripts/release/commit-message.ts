#!/usr/bin/env bun
/**
 * A PR is squash-merged with its title as the subject and its body as the message
 * (the repository's setting), and release-please reads that commit with a strict
 * conventional-commit parser. A body the parser refuses (a word followed by an unclosed `(`,
 * as in "`official_language(`, …") throws, and release-please drops the WHOLE commit
 * with a debug log: no changelog entry, no version bump, nothing red. #391 shipped that
 * way and needed a BEGIN_COMMIT_OVERRIDE after the merge. Of the `BREAKING CHANGE:` footers of
 * one commit it keeps one, as quietly. An `@name` in a line of the changelog becomes a link to that
 * user of GitHub. So the PR-title workflow runs this on the title and body the squash will use, and
 * fails with the line to change.
 *
 * What it reads is release-please's `parseConventionalCommits` (src/commit.ts:
 * preprocessCommitMessage, splitMessages, then @conventional-commits/parser), ported: the
 * package itself is 97 MB of dependencies. The same in 17.6.0 and in the 17.6.1 that
 * release-please-action 5.0.2 runs. 17.12.0 forgives one of the refusals here: it tries again
 * with a space before each body line that opens a scope and does not close it. The action pin in
 * release-please.yml names this file; bumping it means re-reading that source.
 *
 *   PR_TITLE=… PR_BODY=… bun run scripts/release/commit-message.ts
 *   bun run scripts/release/commit-message.ts --breaking origin/main..HEAD
 *
 * The second prints the breaking commits of a branch as the body has to say them: a squash
 * leaves nothing else of them.
 */
import { parser } from '@conventional-commits/parser';

import config from '../../release-please-config.json' with { type: 'json' };
import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { fail, ok } from '../lib/log.ts';

const TYPES = 'feat|fix|docs|style|refactor|perf|test|build|ci|chore|revert';

/** The messages release-please parses for one squash commit, in its order. */
export function releaseMessages(title: string, body: string): string[] {
  // preprocessCommitMessage: an override in the PR body replaces the commit message.
  const override = (body.split('BEGIN_COMMIT_OVERRIDE')[1] ?? '')
    .split('END_COMMIT_OVERRIDE')[0]
    ?.trim();
  const message = override || (body.trim() === '' ? title : `${title}\n\n${body}`);
  // splitMessages: nested commit blocks, then a paragraph opening with a type starts a commit.
  const parts = message.split('BEGIN_NESTED_COMMIT');
  let outer = parts.shift() ?? '';
  const nested: string[] = [];
  for (const part of parts) {
    const [inner = '', ...rest] = part.split('END_NESTED_COMMIT');
    nested.push(inner);
    outer += rest.join('END_NESTED_COMMIT');
  }
  const split = outer
    .split(new RegExp(`\\r?\\n\\r?\\n(?=(?:${TYPES})(?:\\(.*?\\))?: )`))
    .filter(Boolean);
  return [...split, ...nested];
}

/** One problem per message the parser refuses, naming its line. Empty: all parse. */
export function unparsed(title: string, body: string): string[] {
  const problems: string[] = [];
  for (const message of releaseMessages(title, body)) {
    try {
      parser(message);
    } catch (err) {
      const at = /at (\d+):(\d+)/.exec(String(err));
      const line = at ? message.split(/\r?\n/)[Number(at[1]) - 1] : undefined;
      problems.push(
        `release-please cannot parse this commit and would drop it from the changelog: ${String(err).replace(/\n/g, '\\n')}` +
          (line === undefined ? '' : `\n  line ${at?.[1]}: ${line}`) +
          '\n  Reword that line (a word followed by `(` that the line never closes, as `name(`, is the usual cause), or end the body with a' +
          ' BEGIN_COMMIT_OVERRIDE … END_COMMIT_OVERRIDE block of conventional commit lines.',
      );
    }
  }
  return problems;
}

const BREAKING = /^BREAKING[ -]CHANGE: /;

/** One problem per message with more breaking changes than release-please keeps of one: one. */
export function lostBreaking(title: string, body: string): string[] {
  return releaseMessages(title, body).flatMap((message) => {
    const lines = message.split(/\r?\n/);
    const count = lines.filter((line) => BREAKING.test(line)).length;
    if (count < 2) return [];
    return [
      `the commit "${lines.find(Boolean)}" has ${count} BREAKING CHANGE footers, and the changelog keeps one of a commit.` +
        '\n  Give each its own: a paragraph `feat(scope): what`, without a `!`, then the paragraph `BREAKING CHANGE: …`.' +
        '\n  `bun run scripts/release/commit-message.ts --breaking origin/main..HEAD` writes them.',
    ];
  });
}

/** The commit types that have a section of the changelog. */
const SHOWN = new Set(
  config['changelog-sections'].filter((section) => !section.hidden).map(({ type }) => type),
);

/**
 * The `@name`s that a changelog line makes links of: "User URLs" in the writerOpts of
 * conventional-changelog-conventionalcommits, which release-please carries. It asks for no
 * backticks. What has a slash, `@scope/package`, it leaves alone.
 */
const linked = (text: string): string[] =>
  [...text.matchAll(/\B@[a-z0-9](?:-?[a-z0-9/]){0,38}/g)]
    .map(([name]) => name)
    .filter((name) => !name.includes('/'));

/** One problem per changelog line that would name a user of GitHub nobody meant. */
export function mentions(title: string, body: string): string[] {
  return releaseMessages(title, body).flatMap((message) => {
    const lines = message.trim().split(/\r?\n/);
    const [, type = '', bang, subject = ''] =
      /^(\w+)(?:\([^)]*\))?(!?): (.*)$/.exec(lines[0] ?? '') ?? [];
    const at = lines.findIndex((line) => BREAKING.test(line));
    const said =
      SHOWN.has(type) || bang === '!' || at >= 0 ? [{ line: subject, text: subject }] : [];
    // What breaks is copied as it is, to the next footer: GitHub reads it, and leaves code alone.
    const after = at < 0 ? [] : lines.slice(at);
    const end = after.findIndex((line, i) => i > 0 && /^[\w-]+: /.test(line));
    for (const line of after.slice(0, end < 0 ? undefined : end))
      said.push({ line, text: line.replace(/(?<!`)(`+)(?!`).*?(?<!`)\1(?!`)/g, '') });
    return said.flatMap(({ line, text }) => {
      const names = linked(text);
      if (names.length === 0) return [];
      return [
        `${names.join(', ')} would be a link to a user of GitHub in the changelog, in backticks too: "${line}"` +
          '\n  Say it without the @: the `property` decorator, an instance variable `name`.',
      ];
    });
  });
}

/**
 * Of these commit messages the breaking ones, each as a commit in a pull request's body: its
 * subject, without the `!` that splitMessages does not know, and what breaks.
 */
export function breakingCommits(messages: string[]): string[] {
  return messages.flatMap((message) => {
    const [subject = '', ...lines] = message.trim().split('\n');
    const header = /^(\w+(?:\([^)]*\))?)(!?): (.+)$/.exec(subject);
    const at = lines.findIndex((line) => BREAKING.test(line));
    if (!header || (at < 0 && header[2] === '')) return [];
    // To its paragraph's end, or the next footer.
    const after = lines.slice(at + 1);
    const end = after.findIndex((line) => line === '' || /^[\w-]+: /.test(line));
    const said =
      at < 0
        ? `BREAKING CHANGE: ${header[3]}`
        : [lines[at], ...after.slice(0, end < 0 ? undefined : end)].join('\n');
    return [`${header[1]}: ${header[3]}\n\n${said}`];
  });
}

if (import.meta.main) {
  const { values } = cli({
    usage: 'PR_TITLE=… PR_BODY=… bun run scripts/release/commit-message.ts [--breaking <range>]',
    about: "Does release-please read a squash commit whole? Or: a branch's breaking commits.",
    valued: ['--breaking'],
  });
  const range = values['--breaking'];
  if (range !== undefined) {
    const log = await run(['git', 'log', '--reverse', '--no-merges', '-z', '--format=%B', range]);
    if (log.code !== 0) throw new Error(`git log ${range}: ${log.stderr.trim()}`);
    console.log(breakingCommits(log.stdout.split('\0')).join('\n\n'));
    process.exit(0);
  }
  const title = process.env.PR_TITLE;
  if (!title) {
    fail('commit-message: PR_TITLE is required (PR_BODY may be empty)');
    process.exit(2);
  }
  const body = process.env.PR_BODY ?? '';
  const problems = [
    ...unparsed(title, body),
    ...lostBreaking(title, body),
    ...mentions(title, body),
  ];
  for (const problem of problems) fail(problem);
  if (problems.length > 0) process.exit(1);
  ok('the squash commit parses as release-please reads it');
}

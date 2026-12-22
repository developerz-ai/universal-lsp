#!/usr/bin/env bun
/**
 * A PR is squash-merged with its title as the subject and its body as the message
 * (the repository's setting), and release-please reads that commit with a strict
 * conventional-commit parser. A body the parser refuses (a word followed by an unclosed `(`,
 * as in "`official_language(`, …") throws, and release-please drops the WHOLE commit
 * with a debug log: no changelog entry, no version bump, nothing red. #391 shipped that
 * way and needed a BEGIN_COMMIT_OVERRIDE after the merge. So the PR-title workflow runs
 * this on the title and body the squash will use, and fails with the line to change.
 *
 * What it reads is release-please 17.6.0's `parseConventionalCommits` (build/src/commit.js:
 * preprocessCommitMessage, splitMessages, then @conventional-commits/parser), ported: the
 * package itself is 97 MB of dependencies. The action pin in release-please.yml names
 * this file; bumping it means re-reading that source.
 *
 *   PR_TITLE=… PR_BODY=… bun run scripts/release/commit-message.ts
 */
import { parser } from '@conventional-commits/parser';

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

if (import.meta.main) {
  const title = process.env.PR_TITLE;
  if (!title) {
    fail('commit-message: PR_TITLE is required (PR_BODY may be empty)');
    process.exit(2);
  }
  const problems = unparsed(title, process.env.PR_BODY ?? '');
  for (const problem of problems) fail(problem);
  if (problems.length > 0) process.exit(1);
  ok('the squash commit parses as release-please reads it');
}

import { describe, expect, it } from 'bun:test';

import { BACKOFF_MS, type Repo } from './gh.ts';
import { type Answer, failure, fakeGh, graphqlWith, variable } from './gh-fake.ts';
import {
  allThreads,
  finding,
  formatThreads,
  marker,
  parseReplies,
  planReplies,
  postReplies,
  replyBody,
  type Thread,
  template,
} from './pr-threads.ts';

const REPO: Repo = { owner: 'acme', name: 'widget', slug: 'acme/widget' };

const node = (id: string, resolved = false) => ({
  id,
  isResolved: resolved,
  path: `src/${id}.cpp`,
  line: 7,
  originalLine: 3,
  opening: { nodes: [{ body: `**bug** ${id} breaks\nsecond line<!-- machine: tail -->` }] },
});

const page = (nodes: unknown[], next?: string) => ({
  data: {
    repository: {
      pullRequest: {
        reviewThreads: {
          pageInfo: { hasNextPage: next !== undefined, endCursor: next ?? null },
          nodes,
        },
      },
    },
  },
});

const thread = (id: string, resolved = false): Thread => ({
  id,
  resolved,
  path: `src/${id}.cpp`,
  line: 7,
  body: `**bug** ${id} breaks`,
});

describe('allThreads', () => {
  it('follows the cursor to the last page and keeps the finding without its <!-- tail', async () => {
    const fake = fakeGh((args) => {
      const cursor = variable(args, 'c');
      if (cursor === undefined) return page([node('A'), node('B', true)], 'P2');
      if (cursor === 'P2') return page([node('C')]);
      throw new Error(`unexpected cursor ${cursor}`);
    });
    const threads = await allThreads(fake.deps, REPO, 9);
    expect(threads.map((t) => [t.id, t.resolved])).toEqual([
      ['A', false],
      ['B', true],
      ['C', false],
    ]);
    expect(threads[0]?.body).toBe('**bug** A breaks\nsecond line');
    expect(fake.calls.map((args) => variable(args, 'c'))).toEqual([undefined, 'P2']);
    expect(fake.calls[0]).toContain('n=9');
  });

  it('names a pull request that does not exist', async () => {
    const fake = fakeGh(() => ({ data: { repository: { pullRequest: null } } }));
    await expect(allThreads(fake.deps, REPO, 404)).rejects.toThrow(
      'acme/widget has no pull request #404',
    );
  });
});

describe('formatThreads and template', () => {
  it('counts first, then id, place and the finding on one line', () => {
    expect(formatThreads([{ ...thread('A'), body: 'one\ntwo' }])).toEqual([
      'OPEN THREADS: 1',
      'A src/A.cpp:7',
      '   one two',
    ]);
  });

  it('writes a commented finding and an id with a TAB to fill in, per open thread', () => {
    const text = template(12, [{ ...thread('PRRT_a'), body: '\n**bug** first\nmore' }]);
    expect(text).toContain('# src/PRRT_a.cpp:7 — **bug** first\nPRRT_a\t\n');
    expect(parseReplies(text).replies).toEqual([{ id: 'PRRT_a', text: '', line: 5 }]);
  });
});

describe('parseReplies', () => {
  it('reads id TAB text, skips comments and blanks, and turns \\n into a newline', () => {
    const parsed = parseReplies('# note\n\nA\tfixed\\nsee x\nno tab here\n');
    expect(parsed.replies).toEqual([{ id: 'A', text: 'fixed\nsee x', line: 3 }]);
    expect(parsed.errors).toEqual([
      "line 4: no TAB between the thread id and the reply: 'no tab here'",
    ]);
  });
});

describe('planReplies', () => {
  const threads = [thread('A'), thread('B'), thread('R', true)];
  const replies = (text: string) => parseReplies(text).replies;

  it('refuses an unknown id, a duplicate and an empty reply, each with its line', () => {
    const plan = planReplies(5, replies('A\tok\nA\tagain\nZ\twho\nB\t\n'), threads, true);
    expect(plan.errors).toEqual([
      'line 2: A is answered on line 1 already',
      'line 3: Z is not a review thread of PR #5',
      'line 4: B has no reply',
    ]);
  });

  it('lists open threads without a reply and fails unless --partial', () => {
    const strict = planReplies(5, replies('A\tok\n'), threads, false);
    expect(strict.errors[0]).toBe(
      '1 open thread(s) have no reply (answer them, or pass --partial):',
    );
    expect(strict.errors[1]).toContain('B src/B.cpp:7');
    const partial = planReplies(5, replies('A\tok\n'), threads, true);
    expect(partial.errors).toEqual([]);
    expect(partial.missing.map((t) => t.id)).toEqual(['B']);
  });

  it('skips a thread that is already resolved', () => {
    const plan = planReplies(5, replies('A\tok\nB\tok\nR\tok\n'), threads, false);
    expect(plan.errors).toEqual([]);
    expect(plan.post.map(({ thread }) => thread.id)).toEqual(['A', 'B']);
    expect(plan.skip.map(({ thread }) => thread.id)).toEqual(['R']);
  });
});

describe('marker', () => {
  it('names the thread and the text, and hides behind the finding cut', () => {
    const mark = marker('PRRT_a', 'fixed');
    expect(mark).toMatch(/^<!-- bin\/pr:PRRT_a:[0-9a-f]{12} -->$/);
    expect(marker('PRRT_a', 'fixed')).toBe(mark);
    expect(marker('PRRT_a', 'fixed!')).not.toBe(mark);
    expect(marker('PRRT_b', 'fixed')).not.toBe(mark);
    expect(finding(replyBody('PRRT_a', 'fixed'))).toBe('fixed');
  });
});

describe('postReplies', () => {
  const planFor = (ids: string[]) =>
    planReplies(
      5,
      parseReplies(ids.map((id) => `${id}\treply to ${id}`).join('\n')).replies,
      ids.map((id) => thread(id)),
      false,
    );
  const ok: Answer = { data: { x: {} } };
  type Comment = { body: string; viewerDidAuthor: boolean };
  /** One page of a thread's comments. */
  const comments = (nodes: Comment[], next?: string) => ({
    data: {
      node: {
        comments: { pageInfo: { hasNextPage: next !== undefined, endCursor: next ?? null }, nodes },
      },
    },
  });
  const ours = (id: string, text: string): Comment => ({
    body: replyBody(id, text),
    viewerDidAuthor: true,
  });
  const isLookup = (args: string[]) => graphqlWith(args, 'node(id:');
  const replies = (calls: string[][]) =>
    calls.filter((a) => graphqlWith(a, 'addPullRequestReviewThreadReply'));

  it('replies with the marker on the thread and resolves it, by thread id', async () => {
    const fake = fakeGh((args) => (isLookup(args) ? comments([]) : ok));
    const result = await postReplies(fake.deps, planFor(['A']));
    expect(result).toEqual({ posted: 1, skipped: 0, failed: [] });
    const [sent] = replies(fake.calls) as [string[]];
    expect(variable(sent, 't')).toBe('A');
    expect(variable(sent, 'b')).toBe(`reply to A\n\n${marker('A', 'reply to A')}`);
    expect(graphqlWith(fake.calls.at(-1) as string[], 'resolveReviewThread')).toBe(true);
  });

  it('waits out a secondary rate limit, and posts again when the first try did not land', async () => {
    let tries = 0;
    const fake = fakeGh((args) => {
      if (graphqlWith(args, 'addPullRequestReviewThreadReply') && tries++ === 0)
        return failure('HTTP 403: You have exceeded a secondary rate limit');
      // Ours with the same text, but on another thread: not this reply.
      if (isLookup(args)) return comments([ours('Z', 'reply to A')]);
      return ok;
    });
    expect((await postReplies(fake.deps, planFor(['A']))).posted).toBe(1);
    expect(fake.slept).toEqual([BACKOFF_MS[0] as number]);
    expect(replies(fake.calls)).toHaveLength(2);
    expect(fake.err[0]).toContain('secondary rate limit');
  });

  it('finds a reply a 502 landed by its marker, whatever else changed in the thread', async () => {
    let landed = false;
    const fake = fakeGh((args) => {
      if (graphqlWith(args, 'addPullRequestReviewThreadReply')) {
        landed = true;
        return failure('HTTP 502');
      }
      // After the 502: an older comment deleted, a reviewer answer after ours.
      if (isLookup(args))
        return comments(
          landed
            ? [ours('A', 'reply to A'), { body: 'thanks, looks right', viewerDidAuthor: false }]
            : [
                { body: 'finding', viewerDidAuthor: false },
                { body: 'gone soon', viewerDidAuthor: false },
              ],
        );
      return ok;
    });
    expect((await postReplies(fake.deps, planFor(['A']))).posted).toBe(1);
    expect(replies(fake.calls)).toHaveLength(1);
  });

  it('reads every page of comments for the marker', async () => {
    const fake = fakeGh((args) => {
      if (!isLookup(args)) return ok;
      return variable(args, 'c') === 'P2'
        ? comments([ours('A', 'reply to A')])
        : comments([{ body: 'finding', viewerDidAuthor: false }], 'P2');
    });
    await postReplies(fake.deps, planFor(['A']));
    expect(replies(fake.calls)).toHaveLength(0);
    expect(fake.calls.filter((a) => graphqlWith(a, 'resolveReviewThread'))).toHaveLength(1);
  });

  it('posts again over a reply that was edited but kept its marker', async () => {
    const edited = {
      body: `changed my mind\n\n${marker('A', 'reply to A')}`,
      viewerDidAuthor: true,
    };
    const fake = fakeGh((args) => (isLookup(args) ? comments([edited]) : ok));
    await postReplies(fake.deps, planFor(['A']));
    expect(replies(fake.calls)).toHaveLength(1);
  });

  it('does not take a comment that only quotes the marker for ours', async () => {
    const quoted = { body: `> ${replyBody('A', 'reply to A')}`, viewerDidAuthor: false };
    const fake = fakeGh((args) => (isLookup(args) ? comments([quoted]) : ok));
    await postReplies(fake.deps, planFor(['A']));
    expect(replies(fake.calls)).toHaveLength(1);
  });

  it('reports a failed thread with its error, goes on with the rest', async () => {
    const fake = fakeGh((args) => {
      if (isLookup(args)) return comments([]);
      return graphqlWith(args, 'addPullRequest') && variable(args, 't') === 'B'
        ? failure('GraphQL: Could not resolve to a node with the global id of B')
        : ok;
    });
    const result = await postReplies(fake.deps, planFor(['A', 'B', 'C']));
    expect(result.posted).toBe(2);
    expect(result.failed.map((f) => f.id)).toEqual(['B']);
    expect(result.failed[0]?.error).toContain('Could not resolve to a node');
    expect(fake.err.join('\n')).toContain('✖  B src/B.cpp:7 (file line 2)');
    expect(
      fake.calls.filter((a) => graphqlWith(a, 'resolveReviewThread')).map((a) => variable(a, 't')),
    ).toEqual(['A', 'C']);
  });

  it('never touches a resolved thread', async () => {
    const fake = fakeGh(() => ok);
    const plan = planReplies(5, parseReplies('R\tok').replies, [thread('R', true)], false);
    expect(await postReplies(fake.deps, plan)).toEqual({ posted: 0, skipped: 1, failed: [] });
    expect(fake.calls).toEqual([]);
  });
});

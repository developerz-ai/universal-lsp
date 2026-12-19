import { describe, expect, it } from 'bun:test';

import { BACKOFF_MS, type Repo } from './gh.ts';
import { type Answer, failure, fakeGh, graphqlWith, variable } from './gh-fake.ts';
import {
  allThreads,
  formatThreads,
  parseReplies,
  planReplies,
  postReplies,
  type Thread,
  template,
} from './pr-threads.ts';

const REPO: Repo = { owner: 'acme', name: 'widget', slug: 'acme/widget' };

const node = (
  id: string,
  resolved = false,
  latest = { body: 'finding', viewerDidAuthor: false },
) => ({
  id,
  isResolved: resolved,
  path: `src/${id}.cpp`,
  line: 7,
  originalLine: 3,
  opening: { nodes: [{ body: `**bug** ${id} breaks\nsecond line<!-- machine: tail -->` }] },
  latest: { nodes: [latest] },
  count: { totalCount: 1 },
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
  latest: { body: 'finding', mine: false },
  comments: 1,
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
    expect(allThreads(fake.deps, REPO, 404)).rejects.toThrow(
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

describe('postReplies', () => {
  const planFor = (ids: string[], extra: Thread[] = []) =>
    planReplies(
      5,
      parseReplies(ids.map((id) => `${id}\treply to ${id}`).join('\n')).replies,
      [...ids.map((id) => thread(id)), ...extra],
      false,
    );
  const ok: Answer = { data: { x: {} } };

  it('replies on the thread and resolves it, by thread id', async () => {
    const fake = fakeGh(() => ok);
    const result = await postReplies(fake.deps, planFor(['A']));
    expect(result).toEqual({ posted: 1, skipped: 0, failed: [] });
    expect(graphqlWith(fake.calls[0] as string[], 'addPullRequestReviewThreadReply')).toBe(true);
    expect(variable(fake.calls[0] as string[], 't')).toBe('A');
    expect(variable(fake.calls[0] as string[], 'b')).toBe('reply to A');
    expect(graphqlWith(fake.calls[1] as string[], 'resolveReviewThread')).toBe(true);
  });

  it('waits out a secondary rate limit, and posts again when the first try did not land', async () => {
    let replies = 0;
    const fake = fakeGh((args) => {
      if (graphqlWith(args, 'addPullRequestReviewThreadReply') && replies++ === 0)
        return failure('HTTP 403: You have exceeded a secondary rate limit');
      if (graphqlWith(args, 'node(id:')) return since([{ body: 'other', viewerDidAuthor: true }]);
      return ok;
    });
    const result = await postReplies(fake.deps, planFor(['A']));
    expect(result.posted).toBe(1);
    expect(fake.slept).toEqual([BACKOFF_MS[0] as number]);
    expect(replies).toBe(2);
    expect(fake.err[0]).toContain('secondary rate limit');
  });

  /** The thread's comments as GitHub returns them after the first try: `added` since. */
  const since = (added: Array<{ body: string; viewerDidAuthor: boolean }>) => ({
    data: {
      node: {
        comments: {
          totalCount: 1 + added.length,
          nodes: [{ body: 'finding', viewerDidAuthor: false }, ...added],
        },
      },
    },
  });

  it('stops retrying a write that a 502 landed', async () => {
    const fake = fakeGh((args) => {
      if (graphqlWith(args, 'addPullRequestReviewThreadReply')) return failure('HTTP 502');
      if (graphqlWith(args, 'node(id:'))
        return since([{ body: 'reply to A', viewerDidAuthor: true }]);
      return ok;
    });
    expect((await postReplies(fake.deps, planFor(['A']))).posted).toBe(1);
    expect(
      fake.calls.filter((a) => graphqlWith(a, 'addPullRequestReviewThreadReply')),
    ).toHaveLength(1);
  });

  it('finds a reply that landed with a 502 under a reviewer comment that came after it', async () => {
    const fake = fakeGh((args) => {
      if (graphqlWith(args, 'addPullRequestReviewThreadReply')) return failure('HTTP 502');
      if (graphqlWith(args, 'node(id:'))
        return since([
          { body: 'reply to A', viewerDidAuthor: true },
          { body: 'thanks, looks right', viewerDidAuthor: false },
        ]);
      return ok;
    });
    expect((await postReplies(fake.deps, planFor(['A']))).posted).toBe(1);
    expect(
      fake.calls.filter((a) => graphqlWith(a, 'addPullRequestReviewThreadReply')),
    ).toHaveLength(1);
  });

  it('does not take an older identical reply for the one that just failed', async () => {
    let replies = 0;
    const fake = fakeGh((args) => {
      if (graphqlWith(args, 'addPullRequestReviewThreadReply') && replies++ === 0)
        return failure('HTTP 502');
      if (graphqlWith(args, 'node(id:'))
        // The thread's one comment before the try is ours with the same text; nothing since.
        return {
          data: {
            node: {
              comments: { totalCount: 1, nodes: [{ body: 'reply to A', viewerDidAuthor: true }] },
            },
          },
        };
      return ok;
    });
    expect((await postReplies(fake.deps, planFor(['A']))).posted).toBe(1);
    expect(replies).toBe(2);
  });

  it('reports a failed thread with its error, goes on with the rest', async () => {
    const fake = fakeGh((args) =>
      graphqlWith(args, 'addPullRequest') && variable(args, 't') === 'B'
        ? failure('GraphQL: Could not resolve to a node with the global id of B')
        : ok,
    );
    const result = await postReplies(fake.deps, planFor(['A', 'B', 'C']));
    expect(result.posted).toBe(2);
    expect(result.failed.map((f) => f.id)).toEqual(['B']);
    expect(result.failed[0]?.error).toContain('Could not resolve to a node');
    expect(fake.err.join('\n')).toContain('✖  B src/B.cpp:7 (file line 2)');
    expect(
      fake.calls.filter((a) => graphqlWith(a, 'resolveReviewThread')).map((a) => variable(a, 't')),
    ).toEqual(['A', 'C']);
  });

  it('only resolves a thread whose newest comment is already this reply', async () => {
    const fake = fakeGh(() => ok);
    const plan = planFor(['A']);
    (plan.post[0] as { thread: Thread }).thread.latest = { body: 'reply to A', mine: true };
    await postReplies(fake.deps, plan);
    expect(fake.calls.map((a) => graphqlWith(a, 'resolveReviewThread'))).toEqual([true]);
  });

  it('never touches a resolved thread', async () => {
    const fake = fakeGh(() => ok);
    const plan = planReplies(5, parseReplies('R\tok').replies, [thread('R', true)], false);
    expect(await postReplies(fake.deps, plan)).toEqual({ posted: 0, skipped: 1, failed: [] });
    expect(fake.calls).toEqual([]);
  });
});

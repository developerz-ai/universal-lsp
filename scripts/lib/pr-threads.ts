/**
 * Review threads of a pull request: list the open ones, and answer them from a replies
 * file. The file is checked whole before anything is posted, because half a round of
 * replies posted against the wrong ids is worse than none.
 */
import { type Deps, GhError, mutate, PrError, query, type Repo, visible } from './gh.ts';

export interface Thread {
  id: string;
  resolved: boolean;
  path: string;
  line: number | null;
  /** The finding: the first comment, without its `<!--` machine tail. */
  body: string;
}

const THREADS = `query($owner:String!,$name:String!,$n:Int!,$c:String){
repository(owner:$owner,name:$name){pullRequest(number:$n){reviewThreads(first:100,after:$c){
pageInfo{hasNextPage endCursor}
nodes{id isResolved path line originalLine
opening:comments(first:1){nodes{body}}}}}}}`;

interface ThreadNode {
  id: string;
  isResolved: boolean;
  path: string;
  line: number | null;
  originalLine: number | null;
  opening: { nodes: Array<{ body: string }> };
}

interface ThreadPage {
  repository: {
    pullRequest: {
      reviewThreads: {
        pageInfo: { hasNextPage: boolean; endCursor: string | null };
        nodes: ThreadNode[];
      };
    } | null;
  };
}

export const finding = (body: string) => (body.split('<!--')[0] as string).trim();

const toThread = (node: ThreadNode): Thread => ({
  id: node.id,
  resolved: node.isResolved,
  path: node.path,
  line: node.line ?? node.originalLine,
  body: finding(node.opening.nodes[0]?.body ?? ''),
});

/** Every review thread of PR `pr`, resolved ones included, all pages. */
export async function allThreads(deps: Deps, repo: Repo, pr: number): Promise<Thread[]> {
  const threads: Thread[] = [];
  let cursor: string | null = null;
  for (;;) {
    const vars = { owner: repo.owner, name: repo.name, n: pr, ...(cursor ? { c: cursor } : {}) };
    const page: ThreadPage = await query<ThreadPage>(deps, THREADS, vars);
    const review = page.repository.pullRequest?.reviewThreads;
    if (review === undefined) throw new PrError(`${repo.slug} has no pull request #${pr}`);
    threads.push(...review.nodes.map(toThread));
    if (!review.pageInfo.hasNextPage) return threads;
    if (review.pageInfo.endCursor === null || review.pageInfo.endCursor === cursor)
      throw new PrError(`#${pr}: GitHub says there is another page of threads but gives no cursor`);
    cursor = review.pageInfo.endCursor;
  }
}

export const openThreads = async (deps: Deps, repo: Repo, pr: number) =>
  (await allThreads(deps, repo, pr)).filter((thread) => !thread.resolved);

export const where = (thread: Thread) => `${thread.path}:${thread.line ?? '?'}`;

const firstLine = (text: string) => text.split('\n').find((line) => line.trim() !== '') ?? '';

/** The count first, so a reader who stops early still knows how many there are. */
export function formatThreads(open: Thread[]): string[] {
  return [
    `OPEN THREADS: ${open.length}`,
    ...open.flatMap((t) => [`${t.id} ${where(t)}`, `   ${t.body.replace(/\s*\n\s*/g, ' ')}`]),
  ];
}

/** A replies file to fill in: each open thread's finding, then its id and a TAB. */
export function template(pr: number, open: Thread[]): string {
  const head = [
    `# Replies to the open review threads of PR #${pr}: bin/pr reply ${pr} <this file>`,
    '# One line per thread: its id, a TAB, the reply. \\n in a reply is a newline.',
  ];
  const rows = open.flatMap((t) => ['', `# ${where(t)} — ${firstLine(t.body)}`, `${t.id}\t`]);
  return visible(`${[...head, ...rows].join('\n')}\n`);
}

export interface Reply {
  id: string;
  text: string;
  /** 1-based line in the replies file. */
  line: number;
}

/** `id<TAB>text` lines; `#` lines and blank ones are not replies. */
export function parseReplies(text: string): { replies: Reply[]; errors: string[] } {
  const replies: Reply[] = [];
  const errors: string[] = [];
  text.split('\n').forEach((raw, index) => {
    const line = index + 1;
    if (raw.trim() === '' || raw.trimStart().startsWith('#')) return;
    const tab = raw.indexOf('\t');
    if (tab < 0) {
      errors.push(
        `line ${line}: no TAB between the thread id and the reply: '${raw.slice(0, 60)}'`,
      );
      return;
    }
    const id = raw.slice(0, tab).trim();
    replies.push({
      id,
      text: raw
        .slice(tab + 1)
        .replaceAll('\\n', '\n')
        .trim(),
      line,
    });
  });
  return { replies, errors };
}

export interface ReplyPlan {
  post: Array<{ reply: Reply; thread: Thread }>;
  /** Already resolved: a re-run after a partial failure skips what it did. */
  skip: Array<{ reply: Reply; thread: Thread }>;
  /** Open threads the file does not answer. */
  missing: Thread[];
  errors: string[];
}

/** Check every reply against the PR's threads; post nothing unless `errors` is empty. */
export function planReplies(
  pr: number,
  replies: Reply[],
  threads: Thread[],
  partial: boolean,
): ReplyPlan {
  const plan: ReplyPlan = { post: [], skip: [], missing: [], errors: [] };
  const byId = new Map(threads.map((thread) => [thread.id, thread]));
  const seen = new Map<string, number>();
  for (const reply of replies) {
    const thread = byId.get(reply.id);
    const before = seen.get(reply.id);
    seen.set(reply.id, before ?? reply.line);
    if (before !== undefined)
      plan.errors.push(`line ${reply.line}: ${reply.id} is answered on line ${before} already`);
    else if (thread === undefined)
      plan.errors.push(`line ${reply.line}: ${reply.id} is not a review thread of PR #${pr}`);
    else if (reply.text === '') plan.errors.push(`line ${reply.line}: ${reply.id} has no reply`);
    else (thread.resolved ? plan.skip : plan.post).push({ reply, thread });
  }
  plan.missing = threads.filter((thread) => !thread.resolved && !seen.has(thread.id));
  if (!partial && plan.missing.length > 0)
    plan.errors.push(
      `${plan.missing.length} open thread(s) have no reply (answer them, or pass --partial):`,
      ...plan.missing.map((t) => `   ${t.id} ${where(t)} — ${firstLine(t.body)}`),
    );
  return plan;
}

const REPLY = `mutation($t:ID!,$b:String!){
addPullRequestReviewThreadReply(input:{pullRequestReviewThreadId:$t,body:$b}){comment{id}}}`;
const RESOLVE = `mutation($t:ID!){resolveReviewThread(input:{threadId:$t}){thread{isResolved}}}`;
const COMMENTS = `query($t:ID!,$c:String){node(id:$t){... on PullRequestReviewThread{
comments(first:100,after:$c){pageInfo{hasNextPage endCursor} nodes{body viewerDidAuthor}}}}}`;

/**
 * What identifies one reply: the thread and the text, hidden in an HTML comment that
 * travels in the body. A retry or a re-run finds it whatever else the thread gained or
 * lost meanwhile; a count or a timestamp cannot tell that.
 */
export const marker = (threadId: string, text: string) =>
  `<!-- bin/pr:${threadId}:${new Bun.CryptoHasher('sha256').update(text).digest('hex').slice(0, 12)} -->`;

/** GitHub keeps a body as sent, line endings aside. */
const same = (a: string, b: string) => a.replaceAll('\r\n', '\n').trim() === b.trim();

export const replyBody = (threadId: string, text: string) => `${text}\n\n${marker(threadId, text)}`;

/**
 * Whether a comment of ours on the thread is exactly `body`, marker and text: that
 * reply is there. One edited since keeps its marker but not its text, and does not count.
 */
async function posted(deps: Deps, threadId: string, body: string): Promise<boolean> {
  type Page = {
    node: {
      comments: {
        pageInfo: { hasNextPage: boolean; endCursor: string | null };
        nodes: Array<{ body: string; viewerDidAuthor: boolean }>;
      };
    };
  };
  let cursor: string | null = null;
  for (;;) {
    const vars: Record<string, string> = { t: threadId, ...(cursor ? { c: cursor } : {}) };
    const page: Page = await query<Page>(deps, COMMENTS, vars);
    const { pageInfo, nodes } = page.node.comments;
    if (nodes.some((c) => c.viewerDidAuthor && same(c.body, body))) return true;
    if (!pageInfo.hasNextPage) return false;
    if (pageInfo.endCursor === null || pageInfo.endCursor === cursor)
      throw new PrError(`${threadId}: another page of comments but no cursor`);
    cursor = pageInfo.endCursor;
  }
}

/** Pause between two threads: GitHub's secondary limit counts writes per second. */
export const BETWEEN_MS = 1_000;

export interface ReplyResult {
  posted: number;
  skipped: number;
  failed: Array<{ id: string; error: string }>;
}

/**
 * Reply to each planned thread and resolve it. One failure is reported and the rest are
 * still attempted. A reply already there (by its marker) is never posted twice.
 */
export async function postReplies(deps: Deps, plan: ReplyPlan): Promise<ReplyResult> {
  const result: ReplyResult = { posted: 0, skipped: plan.skip.length, failed: [] };
  for (const { thread } of plan.skip)
    deps.out(`-  ${thread.id} ${where(thread)}: already resolved, skipped`);
  for (const [index, { reply, thread }] of plan.post.entries()) {
    if (index > 0) await deps.sleep(BETWEEN_MS);
    try {
      const body = replyBody(thread.id, reply.text);
      // A re-run after a failed resolve finds its reply and only resolves.
      if (!(await posted(deps, thread.id, body)))
        await mutate(deps, REPLY, { t: thread.id, b: body }, () => posted(deps, thread.id, body));
      await mutate(deps, RESOLVE, { t: thread.id });
      result.posted += 1;
      deps.out(`✔  ${thread.id} ${where(thread)}: replied and resolved`);
    } catch (error) {
      if (!(error instanceof GhError || error instanceof SyntaxError)) throw error;
      result.failed.push({ id: thread.id, error: error.message });
      deps.err(`✖  ${thread.id} ${where(thread)} (file line ${reply.line}): ${error.message}`);
    }
  }
  return result;
}

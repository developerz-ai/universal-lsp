/**
 * What the review of a pull request said and opened no thread for: why there was none, and the
 * findings that are in its text alone. A re-review opens threads for what blocks only.
 */
import { type Deps, type Repo, read } from './gh.ts';

export const REVIEW_CHECK = 'developerz.ai review';

/** Why nobody reviewed `sha`, of a review check that ended as `conclusion`; undefined when one did. */
export async function skippedReview(
  deps: Deps,
  repo: Repo,
  sha: string,
  conclusion: string | undefined,
): Promise<string | undefined> {
  if (conclusion !== 'SKIPPED' && conclusion !== 'NEUTRAL') return undefined;
  const check = `check_name=${encodeURIComponent(REVIEW_CHECK)}&filter=latest`;
  const answer = await read(deps, ['api', `repos/${repo.slug}/commits/${sha}/check-runs?${check}`]);
  const { check_runs: runs } = JSON.parse(answer) as {
    check_runs: Array<{ output?: { title?: string | null } }>;
  };
  const why = runs[0]?.output?.title?.replace(/^(?:Skipped|Not reviewed): /, '');
  return `the review was skipped for ${sha}: ${why || `${conclusion}, with no reason given`}`;
}

interface Review {
  user: { login: string } | null;
  state: string;
  commit_id: string;
  body: string;
}

/** Again until nothing changes: what is left of `<!--<!-- a -->-->` may be such a tag itself. */
function withoutMarkup(text: string): string {
  let before: string;
  do {
    before = text;
    text = text.replace(/<!--[\s\S]*?-->|<\/?(?:details|summary|sub)>/g, '');
  } while (text !== before);
  return text;
}

/** The lines of a review's text, without what is there for machines and for a browser. */
const linesOf = (body: string) =>
  withoutMarkup(body)
    .split('\n')
    .filter((line) => line.trim() !== '')
    .map((line) => `   ${line.trimEnd()}`);

/** The last review of each author that has a text of its own: an answer to a thread has none. */
export async function reviewTexts(
  deps: Deps,
  repo: Repo,
  pr: number,
): Promise<(head: string) => string[]> {
  const last = new Map<string, Review>();
  for (let page = 1; ; page++) {
    const path = `repos/${repo.slug}/pulls/${pr}/reviews?per_page=100&page=${page}`;
    const reviews = JSON.parse(await read(deps, ['api', path])) as Review[];
    for (const review of reviews)
      if (linesOf(review.body).length > 0) last.set(review.user?.login ?? 'a deleted user', review);
    if (reviews.length < 100) break;
  }
  return (head) =>
    [...last].flatMap(([login, { state, commit_id: sha, body }]) => [
      `REVIEW by ${login} of ${sha.slice(0, 8)}${sha === head ? '' : ', not the head'}: ${state}`,
      ...linesOf(body),
    ]);
}

/**
 * The release PRs, and of a merged one the tag, its draft and the runs there, made by whoever runs
 * bin/release. GitHub names the account of the token as the author of each of them, for good: a workflow
 * that did this made every release one of `github-actions[bot]`.
 *
 * What is released, and every word of it, is release-please's: its `Manifest`, from the two files that
 * are on `main`, in the version that the workflow's action carried. Here is who may, from what state, and
 * the three things it does not do: give each version a changelog of its own (../lib/changelog.ts), see a
 * draft that is there already, and start the runs at a tag.
 */
import type { GitHub } from 'release-please';

import { byVersion } from '../lib/changelog.ts';
import { call, type Deps, GhError, query, type Repo, read } from '../lib/gh.ts';
import { EXIT } from '../lib/pr-checks.ts';
import { MANIFEST } from '../lint/version-sync.ts';
import { CONFIG, type ReleaseConfig, staleReleaseAs, tagFor } from './release-as-check.ts';

/** Who the token of a workflow run is. */
export const BOT = 'github-actions[bot]';
const MAIN = 'main';

export class ReleaseError extends Error {
  override name = 'ReleaseError';
}

type Fetch = (url: string, init?: RequestInit) => Promise<Response>;

/** bin/release's world: `gh` for what is asked and started, `fetch` for what release-please does. */
export interface ReleaseDeps extends Deps {
  fetch: Fetch;
  /** What `git <args>` prints in this checkout; undefined where it fails. */
  git(args: string[]): Promise<string | undefined>;
}

/** What GitHub's REST API says of a pull request and of a release, as far as it is read here. */
export interface Pull {
  number: number;
  title: string;
  user: { login: string };
  head: { ref: string };
}
export interface Release {
  id: number;
  tag_name: string;
  name: string | null;
  draft: boolean;
  target_commitish: string;
  html_url: string;
  upload_url: string;
}

/**
 * The token that `gh` itself acts with, GH_TOKEN before the login's, so that both halves are one account.
 * From here on no line that is printed has it, whatever an error quotes.
 */
export async function signedIn(deps: ReleaseDeps): Promise<{ token: string; deps: ReleaseDeps }> {
  const token = (await read(deps, ['auth', 'token'])).trim();
  if (token === '') throw new ReleaseError('`gh auth token` printed none. Fix: gh auth login');
  const without = (say: (line: string) => void) => (line: string) =>
    say(line.replaceAll(token, '***'));
  return { token, deps: { ...deps, out: without(deps.out), err: without(deps.err) } };
}

/** A `fetch` for a dry run: a request that would write ends it, whoever asks. */
export const readOnly =
  (fetch: Fetch): Fetch =>
  async (url, init) => {
    const asks =
      new URL(url).pathname === '/graphql' && !/"query":"\s*mutation/.test(`${init?.body}`);
    if ((init?.method ?? 'GET') !== 'GET' && !asks)
      throw new ReleaseError(`a dry run was to write, ${init?.method} ${url}, and did not`);
    return fetch(url, init);
  };

/** release-please on `repo`, with the configuration and the versions of `main` on GitHub. */
async function releasePlease(deps: ReleaseDeps, repo: Repo, token: string, dryRun: boolean) {
  // 97 MB with what it depends on, and `bin/dev help` imports this file.
  const { GitHub, Manifest, setLogger } = await import('release-please');
  const quiet = () => {};
  const warn = (...said: unknown[]) => {
    // Of two products one is always the other's: it says so of each release PR.
    const line = said.join(' ');
    if (!line.includes('does not match configured component'))
      deps.err(`!  release-please: ${line}`);
  };
  // For all of it: its strategies take no logger of their own, and print what they consider.
  setLogger({ error: warn, warn, info: quiet, debug: quiet, trace: quiet });
  const github = await GitHub.create({
    owner: repo.owner,
    repo: repo.name,
    defaultBranch: MAIN,
    token,
    fetch: dryRun ? readOnly(deps.fetch) : deps.fetch,
  });
  const manifest = await Manifest.fromManifest(github, MAIN);
  const build = manifest.buildPullRequests.bind(manifest); // createPullRequests() asks it too
  manifest.buildPullRequests = async () =>
    (await build()).map((pull) => ({ ...pull, updates: byVersion(pull.updates) }));
  return { github, manifest };
}

/** Where a tag is; undefined where there is none of that very name. */
async function tagged(deps: Deps, repo: Repo, tag: string): Promise<string | undefined> {
  const answer = await read(deps, ['api', `repos/${repo.slug}/git/matching-refs/tags/${tag}`]);
  const refs = JSON.parse(answer) as Array<{ ref: string; object: { sha: string } }>;
  return refs.find(({ ref }) => ref === `refs/tags/${tag}`)?.object.sha;
}

/** The open pull requests that release-please made, by the name it gives their branch. */
async function openPulls(deps: Deps, repo: Repo): Promise<Pull[]> {
  const path = `repos/${repo.slug}/pulls?state=open&base=${MAIN}&per_page=100`;
  const pulls = JSON.parse(await read(deps, ['api', path])) as Pull[];
  return pulls.filter(({ head }) => head.ref.startsWith(`release-please--branches--${MAIN}--`));
}

/** Why nothing may be released as this account or from this checkout. It says which two they are. */
async function notFromHere(deps: ReleaseDeps, repo: Repo): Promise<string[]> {
  const { viewer } = await query<{ viewer: { login: string } }>(deps, '{ viewer { login } }', {});
  const answer = await read(deps, ['api', `repos/${repo.slug}/git/ref/heads/${MAIN}`]);
  const there = (JSON.parse(answer) as { object: { sha: string } }).object.sha;
  const here = (await deps.git(['rev-parse', '--verify', '--quiet', `refs/heads/${MAIN}`]))?.trim();
  deps.out(`${repo.slug}, as ${viewer.login}, ${MAIN} at ${there.slice(0, 9)}`);
  const why: string[] = [];
  if (viewer.login === BOT)
    why.push(
      `this is ${BOT}, and a release is somebody's. Fix: gh auth login, or GH_TOKEN of an account or an app of its own`,
    );
  if (here !== there)
    why.push(
      `${MAIN} is at ${here?.slice(0, 9) ?? 'no commit'} in this checkout and at ${there.slice(0, 9)} on GitHub. Fix: git pull there, or git fetch origin ${MAIN}:${MAIN} where it is not checked out`,
    );
  return why;
}

/** Says why not; the exit code. */
function refuse(deps: Deps, why: string[]): number {
  for (const line of why) deps.err(`✖  ${line}`);
  deps.err('✖  Nothing was written.');
  return EXIT.refused;
}

/** Opens a release PR for each product that has something to release, or writes the open one anew. */
export async function releasePulls(deps: ReleaseDeps, repo: Repo, token: string, dryRun: boolean) {
  const why = await notFromHere(deps, repo);
  const { github, manifest } = await releasePlease(deps, repo, token, dryRun);

  for (const { tag, pullRequest } of await manifest.buildReleases())
    why.push(`#${pullRequest.number} is merged and has no ${tag} yet. Fix: bin/release tag, first`);
  const config = await github.getFileJson<ReleaseConfig>(CONFIG, MAIN);
  const pinned = Object.values(config.packages).flatMap((product) =>
    product['release-as'] === undefined ? [] : [tagFor(product, product['release-as'])],
  );
  const there = await Promise.all(pinned.map((tag) => tagged(deps, repo, tag)));
  why.push(
    ...staleReleaseAs(
      config,
      pinned.filter((_, i) => there[i] !== undefined),
    ),
  );
  const open = await openPulls(deps, repo);
  for (const { number } of open.filter(({ user }) => user.login === BOT))
    why.push(
      `#${number} was opened by ${BOT}, who stays its author. Fix: gh pr close ${number} --delete-branch`,
    );
  if (why.length > 0 && !dryRun) return refuse(deps, why);

  const wanted = await manifest.buildPullRequests();
  if (wanted.length === 0) deps.out('nothing to release: no feat, fix or perf since the last one');
  for (const { title, headRefName, body } of wanted) {
    const number = open.find(({ head }) => head.ref === headRefName)?.number;
    deps.out(`${number === undefined ? 'open' : `refresh #${number}`}: ${title}`);
    if (dryRun) deps.out(`\n${body}\n`);
  }
  if (why.length > 0) return refuse(deps, why);
  if (dryRun) deps.out('dry run: nothing was written');
  if (dryRun || wanted.length === 0) return EXIT.ok;
  for (const made of await manifest.createPullRequests())
    if (made !== undefined)
      deps.out(
        `#${made.number} ${made.title}: https://github.com/${repo.slug}/pull/${made.number}`,
      );
  return EXIT.ok;
}

/** What nothing waits for: a release may be public before one of these was started. */
const BENCHES = ['micro.yml', 'perf.yml'];
/** What runs at a tag. First what release.yml waits for, last the benches. */
export const runsAt = (tag: string): string[] =>
  tag.startsWith('v') ? ['rust-truth.yml', 'deep.yml', 'release.yml', ...BENCHES] : ['release.yml'];
const VERSION_TAG = /^(?:graph-lite-)?v\d/;

/** Whether `workflow` was started at `tag`, however that run ended: a red one is run again by itself. */
async function started(deps: Deps, repo: Repo, workflow: string, tag: string): Promise<boolean> {
  const path = `repos/${repo.slug}/actions/workflows/${workflow}/runs?branch=${tag}&per_page=1`;
  const answer = await read(deps, ['api', path]);
  return (JSON.parse(answer) as { total_count: number }).total_count > 0;
}

/** Starts each of `runs`; whether all were. One that is refused holds back none of the others. */
async function start(deps: Deps, repo: Repo, runs: Array<[workflow: string, tag: string]>) {
  let all = true;
  for (const [workflow, tag] of runs) {
    const args = ['workflow', 'run', workflow, '--repo', repo.slug, '--ref', tag];
    if (workflow === 'release.yml') args.push('-f', `tag=${tag}`);
    try {
      await call(deps, args, () => started(deps, repo, workflow, tag));
      deps.out(`started ${workflow} at ${tag}`);
    } catch (error) {
      if (!(error instanceof GhError)) throw error;
      deps.err(`✖  ${workflow} was not started at ${tag}: ${error.message}`);
      all = false;
    }
  }
  return all;
}

/**
 * GitHub takes a second draft of one tag for a new release, and release-please asks for one wherever
 * the label of the PR says that nobody tagged it. What is there already is its answer then, and the
 * label follows.
 */
function keepWhatIsThere(github: GitHub, of: (tag: string) => Release | undefined) {
  const make = github.createRelease.bind(github);
  github.createRelease = async (release, options) => {
    const there = of(release.tag.toString());
    if (there === undefined) return make(release, options);
    return {
      id: there.id,
      tagName: there.tag_name,
      sha: there.target_commitish,
      url: there.html_url,
      draft: there.draft,
      uploadUrl: there.upload_url,
      ...(there.name === null ? {} : { name: there.name }),
    };
  };
}

/**
 * Of each merged release PR the tag, its draft and the runs there. It reads what GitHub has and does what
 * is missing, so that it goes on wherever an earlier one ended.
 */
export async function releaseTags(deps: ReleaseDeps, repo: Repo, token: string, dryRun: boolean) {
  const why = await notFromHere(deps, repo);
  const { github, manifest } = await releasePlease(deps, repo, token, dryRun);
  const merged = await manifest.buildReleases();
  const releases = JSON.parse(
    await read(deps, ['api', `repos/${repo.slug}/releases?per_page=100`]),
  ) as Release[];
  const of = (tag: string) => releases.find(({ tag_name }) => tag_name === tag);

  const drafts = releases.filter((one) => one.draft && VERSION_TAG.test(one.tag_name));
  const tags = new Set(drafts.map(({ tag_name }) => tag_name));
  for (const { tag, sha, pullRequest } of merged) {
    const name = tag.toString();
    const at = await tagged(deps, repo, name);
    const from = `#${pullRequest.number}, merged as ${sha.slice(0, 9)}`;
    if (at !== undefined && at !== sha)
      why.push(`${name} is at ${at.slice(0, 9)} already, and not at ${from}: a tag never moves`);
    if (of(name) === undefined) tags.add(name);
    const left = at === undefined ? 'tag and draft' : 'draft';
    deps.out(`${of(name) === undefined ? left : 'label as released'}: ${name}, from ${from}`);
  }
  // The last of each product, where it is public already: release.yml may be through before somebody
  // comes back for a bench that GitHub refused. Of an older one GitHub has forgotten the runs.
  const config = await github.getFileJson<ReleaseConfig>(CONFIG, MAIN);
  const versions = await github.getFileJson<Record<string, string>>(MANIFEST, MAIN);
  const last = Object.entries(config.packages)
    .map(([path, product]) => tagFor(product, versions[path] ?? ''))
    .filter((tag) => of(tag)?.draft === false);

  const runs: Array<[string, string]> = [];
  for (const tag of new Set([...tags, ...last]))
    for (const workflow of runsAt(tag))
      if (tags.has(tag) || BENCHES.includes(workflow))
        if (!(await started(deps, repo, workflow, tag))) runs.push([workflow, tag]);
  for (const [workflow, tag] of runs) deps.out(`start: ${workflow} at ${tag}`);

  for (const { number, title } of await openPulls(deps, repo)) {
    const line = `#${number} is not merged, so it gets no tag: ${title}`;
    if (merged.length + drafts.length + runs.length > 0) deps.out(line);
    else why.push(line);
  }
  if (merged.length + drafts.length + runs.length + why.length === 0)
    why.push('no release PR is merged or open. Fix: bin/release pr');
  if (why.length > 0) return refuse(deps, why);
  if (merged.length + runs.length === 0)
    deps.out(`${[...tags].join(', ')}: drafted, and all of it is started`);
  if (dryRun) deps.out('dry run: nothing was written');
  if (dryRun) return EXIT.ok;

  if (merged.length > 0) {
    keepWhatIsThere(github, of);
    for (const made of await manifest.createReleases())
      if (made !== undefined) deps.out(`drafted ${made.tagName}: ${made.url}`);
  }
  return (await start(deps, repo, runs)) ? EXIT.ok : EXIT.failed;
}

/**
 * A repository on a fake GitHub, for the tests of bin/release: it keeps what is written to it, and
 * `gh` and release-please's own requests both reach it. Its files are this checkout's, so what is
 * released here is what the configuration in the tree would release.
 */
import { runsAt } from '../release/cut.ts';
import { REPO_ROOT } from './git.ts';

export const SLUG = 'acme/widget';
export const TOKEN = 'gho_not-to-be-seen';
const sha = (of: string) => new Bun.CryptoHasher('sha1').update(of).digest('hex');
const read = (path: string) => Bun.file(`${REPO_ROOT}/${path}`).text();

const FILES = [
  'release-please-config.json',
  '.release-please-manifest.json',
  'CHANGELOG.md',
  'engine/include/engine/version.h',
  'graph-lite/CHANGELOG.md',
  'graph-lite/CMakeLists.txt',
  'graph-lite/include/graph-lite.h',
];
const files = Object.fromEntries(
  await Promise.all(FILES.map(async (path) => [path, await read(path)] as const)),
);
export const released = JSON.parse(files['.release-please-manifest.json'] as string) as {
  '.': string;
  'graph-lite': string;
};

export interface FakePull {
  number: number;
  title: string;
  body: string;
  state: 'open' | 'closed';
  user: { login: string };
  head: { ref: string; label: string; sha: string };
  base: { ref: string };
  labels: Array<{ name: string }>;
  merged_at: string | null;
  merge_commit_sha: string | null;
  html_url: string;
}
interface FakeRelease {
  id: number;
  tag_name: string;
  name: string;
  body: string;
  draft: boolean;
  target_commitish: string;
  html_url: string;
  upload_url: string;
  author: { login: string };
}
type Row = Record<string, unknown>;

/** An answer that is an error, as GitHub gives one. */
class Refused extends Error {
  constructor(
    readonly status: number,
    message: string,
  ) {
    super(message);
  }
}

export class ReleaseWorld {
  viewer = 'maria';
  /** What is on `main`. */
  files = { ...files };
  /** `main` in the checkout; undefined: the same as on GitHub. */
  local: string | undefined;
  pulls: FakePull[] = [];
  releases: FakeRelease[] = [];
  tags: Record<string, string> = {};
  branches: Record<string, string> = {};
  /** Each run that was started, `deep.yml v1.7.0`, and each comment on a pull request. */
  runs: string[] = [];
  comments: string[] = [];
  /** What was written, `POST releases`, in its order; and what each commit's tree changed. */
  writes: string[] = [];
  trees: Record<string, Record<string, string>> = {};
  /** The writes that GitHub answers with a 502, by their start. */
  down: string[] = [];
  commits: Array<{ sha: string; message: string; files: string[]; pull?: FakePull }> = [];

  /** Both products released, and since then one `feat` in the engine. */
  constructor() {
    this.release('ulsp', `v${released['.']}`);
    this.release('graph-lite', `graph-lite-v${released['graph-lite']}`);
    this.push('feat: it opens an index in half the time', ['engine/src/a.cpp']);
  }

  get main() {
    return this.commits[0]?.sha as string;
  }

  push(message: string, changed: string[], pull?: FakePull) {
    const commit = { sha: sha(`${this.commits.length} ${message}`), message, files: changed };
    this.commits.unshift(pull ? { ...commit, pull } : commit);
    return commit.sha;
  }

  pull(component: string, title: string, more: Partial<FakePull> = {}): FakePull {
    const ref = `release-please--branches--main--components--${component}`;
    const number = 100 + this.pulls.length;
    const made: FakePull = {
      number,
      title,
      body: '',
      state: 'open',
      user: { login: this.viewer },
      head: { ref, label: `acme:${ref}`, sha: sha(title) },
      base: { ref: 'main' },
      labels: [{ name: 'autorelease: pending' }],
      merged_at: null,
      merge_commit_sha: null,
      html_url: `https://github.com/${SLUG}/pull/${number}`,
      ...more,
    };
    this.pulls.push(made);
    return made;
  }

  /** As the squash merge of a release PR leaves it: nobody has tagged it yet. */
  merge(pull: FakePull) {
    pull.state = 'closed';
    pull.merged_at = '2027-01-01T00:00:00Z';
    pull.merge_commit_sha = this.push(pull.title, ['CHANGELOG.md'], pull);
    Object.assign(this.files, this.trees[this.branches[pull.head.ref] ?? '']);
    return pull.merge_commit_sha;
  }

  private release(component: string, tag: string) {
    const pull = this.pull(component, `chore(main): release ${tag}`);
    this.tags[tag] = this.merge(pull);
    pull.labels = [{ name: 'autorelease: tagged' }];
    this.draft(tag).draft = false;
    this.runs.push(...runsAt(tag).map((workflow) => `${workflow} ${tag}`));
  }

  draft(tag: string): FakeRelease {
    const made = {
      id: this.releases.length + 1,
      tag_name: tag,
      name: tag,
      body: '',
      draft: true,
      target_commitish: this.tags[tag] as string,
      html_url: `https://github.com/${SLUG}/releases/${tag}`,
      upload_url: `https://uploads.github.com/${tag}`,
      author: { login: this.viewer },
    };
    this.releases.unshift(made);
    return made;
  }

  private number(path: string) {
    const pull = this.pulls.find(({ number }) => `${number}` === path.split('/')[1]);
    if (pull === undefined) throw new Refused(404, `no ${path}`);
    return pull;
  }

  private write(what: string, body: Row): unknown {
    this.writes.push(what);
    if (this.down.some((start) => what.startsWith(start))) throw new Refused(502, 'Bad Gateway');
    const text = (key: string) => String(body[key]);
    const [method = ''] = what.split(' ');
    const path = what.slice(method.length + 1);
    if (path === 'git/refs') {
      const [, kind, name = ''] = /^refs\/(tags|heads)\/(.*)$/.exec(text('ref')) ?? [];
      const refs = kind === 'tags' ? this.tags : this.branches;
      if (name in refs) throw new Refused(422, 'Reference already exists');
      refs[name] = text('sha');
      return { ref: body.ref, url: '', object: { sha: body.sha } };
    }
    if (path.startsWith('git/refs/heads/')) {
      this.branches[path.slice('git/refs/heads/'.length)] = text('sha');
      return { object: { sha: body.sha } };
    }
    if (path === 'git/trees') {
      const tree = body.tree as Array<{ path: string; content: string }>;
      const id = sha(JSON.stringify(tree));
      this.trees[id] = Object.fromEntries(tree.map((file) => [file.path, file.content]));
      return { sha: id };
    }
    if (path === 'git/commits') {
      const id = sha(`${text('message')} ${text('tree')}`);
      this.trees[id] = this.trees[text('tree')] ?? {};
      return { sha: id, url: '' };
    }
    if (path === 'pulls') {
      const branch = text('head').replace(/^acme:/, '');
      const component = branch.split('--').at(-1) as string;
      return this.pull(component, text('title'), { body: text('body'), labels: [] });
    }
    if (method === 'PATCH') return Object.assign(this.number(path), body);
    if (path === 'releases') {
      const tag = text('tag_name');
      // A draft does not stand in the way of another one: GitHub then has two.
      if (this.releases.some((one) => one.tag_name === tag && !one.draft))
        throw new Refused(422, 'Validation Failed');
      return Object.assign(this.draft(tag), { body: text('body'), name: text('name') });
    }
    const pull = this.number(path);
    if (path.endsWith('/comments')) {
      this.comments.push(text('body'));
      return { html_url: '' };
    }
    if (method === 'DELETE') {
      const label = path.slice(path.lastIndexOf('/') + 1);
      pull.labels = pull.labels.filter(({ name }) => name !== label);
    } else pull.labels.push(...(body.labels as string[]).map((name) => ({ name })));
    return pull.labels;
  }

  private get(path: string, query: URLSearchParams): unknown {
    if (path === '') return { default_branch: 'main' };
    if (path === 'branches/main') return { commit: { sha: this.main } };
    if (path === 'releases') return this.releases;
    if (path === 'pulls') {
      const head = query.get('head');
      return this.pulls.filter(
        (pull) =>
          pull.state === (query.get('state') ?? 'open') && (!head || pull.head.label === head),
      );
    }
    if (path.startsWith('pulls/')) return this.number(path);
    if (path.startsWith('git/matching-refs/tags/')) {
      const start = path.slice('git/matching-refs/tags/'.length);
      return Object.entries(this.tags)
        .filter(([tag]) => tag.startsWith(start))
        .map(([tag, at]) => ({ ref: `refs/tags/${tag}`, object: { sha: at } }));
    }
    if (path.startsWith('git/ref/heads/')) {
      const name = path.slice('git/ref/heads/'.length);
      const at = name === 'main' ? this.main : this.branches[name];
      if (at === undefined) throw new Refused(404, 'Not Found');
      return { ref: `refs/heads/${name}`, object: { sha: at } };
    }
    if (path.startsWith('git/trees/'))
      return {
        truncated: false,
        tree: FILES.map((file) => ({ path: file, sha: sha(file), mode: '100644', type: 'blob' })),
      };
    if (path.startsWith('git/blobs/')) {
      const file = FILES.find((one) => path.endsWith(sha(one))) as string;
      return { content: Buffer.from(this.files[file] as string).toString('base64') };
    }
    if (path.startsWith('git/commits/')) return { tree: { sha: sha('tree') } };
    const commit = this.commits.find((one) => path === `commits/${one.sha}`);
    if (commit) return { files: commit.files.map((filename) => ({ filename })) };
    const [, workflow] = /^actions\/workflows\/([^/]+)\/runs$/.exec(path) ?? [];
    if (workflow === undefined) throw new Error(`unexpected GET ${path}`);
    return {
      total_count: this.runs.filter((one) => one === `${workflow} ${query.get('branch')}`).length,
    };
  }

  private graphql(query: string): unknown {
    if (query.includes('viewer')) return { viewer: { login: this.viewer } };
    const pageInfo = { hasNextPage: false, endCursor: null };
    if (query.startsWith('query releases')) {
      const nodes = this.releases.map((one) => ({
        name: one.name,
        tag: { name: one.tag_name },
        tagCommit: { oid: this.tags[one.tag_name] },
        description: one.body,
        isDraft: one.draft,
        url: one.html_url,
      }));
      return { repository: { releases: { nodes, pageInfo } } };
    }
    if (!query.startsWith('query pullRequestsSince')) throw new Error(`unexpected ${query}`);
    const nodes = this.commits.map(({ sha: oid, message, files: changed, pull }) => ({
      sha: oid,
      message,
      author: { name: 'm', email: 'm@localhost', user: { login: 'maria' } },
      associatedPullRequests: {
        nodes: pull
          ? [
              {
                number: pull.number,
                title: pull.title,
                body: pull.body,
                baseRefName: 'main',
                headRefName: pull.head.ref,
                labels: { nodes: pull.labels },
                mergeCommit: { oid },
                files: { nodes: changed.map((path) => ({ path })), pageInfo },
              },
            ]
          : [],
      },
    }));
    return { repository: { ref: { target: { history: { nodes, pageInfo } } } } };
  }

  /** What GitHub answers to a request, whoever sends it. */
  private answer(method: string, url: string, body: Row): unknown {
    const { pathname, searchParams } = new URL(url, 'https://api.github.com');
    if (pathname === '/graphql') return { data: this.graphql(String(body.query).trim()) };
    const path = decodeURIComponent(pathname).replace(/^\/repos\/acme\/widget\/?/, '');
    return method === 'GET' ? this.get(path, searchParams) : this.write(`${method} ${path}`, body);
  }

  fetch = async (url: string, init: RequestInit = {}): Promise<Response> => {
    const headers = { 'content-type': 'application/json; charset=utf-8' };
    try {
      const body = JSON.parse(`${init.body ?? '{}'}`) as Row;
      return Response.json(this.answer(init.method ?? 'GET', url, body), { headers });
    } catch (error) {
      if (!(error instanceof Refused)) throw error;
      return Response.json({ message: error.message }, { status: error.status, headers });
    }
  };

  gh = (args: string[]): string | { code: number; stdout: string; stderr: string } => {
    const [command, path = ''] = args;
    if (args.join(' ') === 'auth token') return `${TOKEN}\n`;
    if (command === 'repo') return `${SLUG}\n`;
    if (command === 'workflow') {
      const [, , workflow, , , , tag] = args;
      const what = `run ${workflow} ${tag}`;
      this.writes.push(what);
      if (this.down.includes(what)) return { code: 1, stdout: '', stderr: 'HTTP 403: no' };
      this.runs.push(`${workflow} ${tag}`);
      return '';
    }
    if (command !== 'api') throw new Error(`unexpected gh ${args.join(' ')}`);
    const query = args.find((arg) => arg.startsWith('query='))?.slice('query='.length);
    return JSON.stringify(this.answer('GET', `/${path}`, { query }));
  };
}

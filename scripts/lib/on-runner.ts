/**
 * A workflow over this checkout as it is now, started by the push of a branch that is there for that
 * alone: what `bin/dev remote` and `bin/dev profile-release` share. A workflow that only a person may
 * start (`workflow_dispatch`) has to be on main first; one that a push starts runs from any branch.
 *
 * The commits and the uncommitted changes go to `<prefix>/<branch>/<id>`, as one commit on top. This
 * waits for the run and deletes the branch, however it ends. Your branch and index stay as they were.
 * The id is new each time, so nothing is ever pushed over, and what is deleted is this run's own.
 *
 * WHAT GOES IS PUBLIC, AND STAYS SO: GitHub serves a commit after its branch is gone. Trying what
 * is not committed is what this is for, so an edit of a tracked file goes, and is named before the
 * push. A file git does not know stays here until `git add` says it may go, an ignored one always,
 * and what looks like a secret, in any commit that origin has not, stops the push
 * (scripts/lib/looks-secret.ts).
 */
import { run, stopOnSignals } from './cmd.ts';
import { REPO_ROOT } from './git.ts';
import { fail, step, warn } from './log.ts';
import { secretsIn } from './looks-secret.ts';
import { scratchDir } from './scratch.ts';

/** A fake GitHub in a test answers at once. */
const POLL_MS = Number(process.env.ULSP_REMOTE_POLL_MS ?? 15_000);
/** GitHub starts a run for a push within seconds, or not at all. */
const LOOKS_FOR_RUN = 12;

export interface Asked {
  /** The branch begins so, which is what starts `workflow`. */
  prefix: 'remote' | 'profile';
  workflow: string;
  /** What this is: the first line of the snapshot's message. */
  title: string;
  /** What goes public beside the checkout. */
  brings: string;
  /** What is run on, for the line that names the run. */
  over: string;
  /** Files for the workflow alone, in `.remote/`. */
  files?: Record<string, string>;
  /** That commit of that branch, and nothing of this checkout. */
  commit?: { branch: string; sha: string };
}

export interface Ended {
  id: number;
  /** Where it ran, for who asks `gh` more about it: `--repo <repo>`. */
  repo: string;
  url: string;
  conclusion: string;
}

const git = async (argv: string[], env: Record<string, string> = {}) => {
  const all = { ...process.env, ...env, GIT_NO_REPLACE_OBJECTS: '1' }; // what is pushed is not replaced
  const res = await run(['git', ...argv], REPO_ROOT, all);
  if (res.code !== 0) throw new Error(`git ${argv[0]} exited ${res.code}: ${res.stderr.trim()}`);
  return res.stdout.trim();
};
const gh = async <T>(argv: string[]): Promise<T | undefined> => {
  const res = await run(['gh', ...argv], REPO_ROOT);
  if (res.code !== 0) warn(`gh ${argv.slice(0, 2).join(' ')}: ${res.stderr.trim()}`);
  return res.code === 0 ? (JSON.parse(res.stdout) as T) : undefined;
};

/** The checkout, or that commit, as a commit on top, made in an index of its own. */
async function snapshot({ title, files = {}, commit }: Asked, branch: string): Promise<string> {
  using scratch = scratchDir('ulsp-remote-');
  const GIT_INDEX_FILE = `${scratch.dir}/index`;
  if (commit) await git(['read-tree', commit.sha], { GIT_INDEX_FILE });
  else {
    await Bun.write(
      GIT_INDEX_FILE,
      Bun.file(await git(['rev-parse', '--path-format=absolute', '--git-path', 'index'])),
    );
    await git(['add', '--update'], { GIT_INDEX_FILE });
  }
  for (const [name, text] of Object.entries(files)) {
    const path = `${scratch.dir}/${name}`;
    await Bun.write(path, `${text}\n`);
    const blob = await git(['hash-object', '-w', '--no-filters', path]);
    const entry = `100644,${blob},.remote/${name}`;
    await git(['update-index', '--add', '--cacheinfo', entry], { GIT_INDEX_FILE });
  }
  const tree = await git(['write-tree'], { GIT_INDEX_FILE });
  // The branch too: two runs of one second would else be one commit, and one run on GitHub.
  const message = ['-m', title, '-m', branch];
  return git(['commit-tree', tree, '-p', commit?.sha ?? 'HEAD', ...message]);
}

/** `owner/name` in `git@github.com:owner/name.git`, `https://github.com/owner/name` and the like. */
const SLUG = /^(?:[a-z+]+:\/\/[^/]+\/|[^/:]+:)([\w.-]+\/[\w.-]+?)(?:\.git)?\/?$/;

/**
 * Where a push goes, which need not be where `origin` fetches from, and its name on GitHub. `gh` would
 * ask another one by itself: a fork's upstream, or what GH_REPO says.
 */
async function destination(): Promise<{ to: string; repo: string }> {
  const [to = '', ...more] = (await git(['remote', 'get-url', '--push', '--all', 'origin'])).split(
    '\n',
  );
  if (more.length > 0)
    throw new Error(
      `origin is pushed to ${more.length + 1} places, and what each has is not one answer. ` +
        'Leave it one: git remote set-url --delete --push origin <the other>',
    );
  const [, repo] = SLUG.exec(to) ?? [];
  if (repo === undefined)
    throw new Error(
      `origin is pushed to '${to.replace(/\/\/[^/@]*@/, '//')}', which is no <owner>/<name> on GitHub, ` +
        'and only there a run would start. Fix: git remote set-url --push origin git@github.com:<owner>/<name>.git',
    );
  return { to, repo };
}

/** Says what the push of `commit` makes public, and stops at what must not be. */
async function announce(to: string, commit: string, start: string, brings: string) {
  // Asked of origin: a tracking ref here says what a branch held once, and may still name one that
  // was taken down for what was in it. Fetched by commit, which changes no ref of yours.
  const heads = await git(['ls-remote', '--heads', to]);
  const theirs = heads.split('\n').map((line) => line.split('\t')[0] ?? '');
  await git(['fetch', '--quiet', '--no-tags', '--no-write-fetch-head', to, ...theirs]);
  const since = ['--not', ...theirs];
  const listed = await git([
    'diff-tree',
    '-r',
    '-z',
    '--name-status',
    '--no-renames',
    start,
    commit,
  ]);
  const changes = [...listed.matchAll(/([A-Z])\0([^\0]+)\0/g)]
    .filter(([, , path]) => !path?.startsWith('.remote/'))
    .map(([, how, path]) => `   ${how} ${path}`);
  const commits = await git(['rev-list', '--count', start, ...since]);
  step(
    `goes public, for good: ${brings}, ${commits} commit(s) origin does not have, ` +
      `${changes.length} uncommitted change(s)${changes.length > 0 ? ':' : ''}`,
  );
  if (changes.length > 0) console.log(changes.join('\n'));

  // The command is in the snapshot's message too.
  const itself = [
    '.remote/run.sh',
    `the message of ${await git(['rev-parse', '--short', commit])}`,
  ];
  const secrets = (await secretsIn(REPO_ROOT, [commit, ...since])).map((what) =>
    itself.includes(what) ? 'the command itself' : what,
  );
  if (secrets.length === 0) return;
  fail(
    `looks like a secret: ${[...new Set(secrets)].join(', ')}. Nothing was pushed.\n` +
      '   Fix: take it out, of every commit origin does not have too. If it may be public: commit and push it yourself first',
  );
  process.exit(1);
}

interface Run {
  status: string;
  conclusion: string;
  url: string;
}

/** What the REST API lists. */
interface Listed {
  workflow_runs: Array<{
    id: number;
    path: string;
    status: string;
    conclusion: string;
    html_url: string;
  }>;
}

/** Pushes the snapshot, waits for the run it starts, and takes the branch away again. */
export async function onRunner(asked: Asked): Promise<Ended> {
  const { prefix, workflow, brings, over: on, commit: given } = asked;
  const left = (await git(['ls-files', '--others', '--exclude-standard']))
    .split('\n')
    .filter(Boolean);
  if (left.length > 0 && given === undefined)
    warn(
      `${left.length} file(s) git does not know stay here: ${left.slice(0, 5).join(', ')}` +
        `${left.length > 5 ? ', …' : ''}. If they may be public: git add`,
    );

  const { to, repo } = await destination();
  const own = given?.branch ?? (await git(['rev-parse', '--abbrev-ref', 'HEAD']));
  const from = own === 'HEAD' ? await git(['rev-parse', '--short', 'HEAD']) : own;
  const branch = `${prefix}/${from}/${crypto.randomUUID().slice(0, 8)}`;
  const commit = await snapshot(asked, branch);
  await announce(to, commit, given?.sha ?? 'HEAD', brings);

  // Of this branch and by the file of its workflow: another one may run over that commit too. Not by
  // the workflow's name, as `gh run list` asks: GitHub knows one by name only once main has it.
  const query = new URLSearchParams({ head_sha: commit, branch, event: 'push' });
  const listing = ['api', `repos/${repo}/actions/runs?${query}`];
  const ours = (listed?: Listed) =>
    listed?.workflow_runs.find(
      ({ path }) => path.split('@')[0] === `.github/workflows/${workflow}`,
    );
  let id: number | undefined;
  let over = false;
  let refused = false;
  // However this ends, Ctrl-C included, no branch stays and nothing runs for nobody.
  stopOnSignals();
  process.once('exit', () => {
    if (refused) return;
    const quiet = { cwd: REPO_ROOT, stderr: 'ignore' } as const;
    if (!over) {
      if (id === undefined) {
        // Asked again: it may have started since the last look.
        const { exitCode, stdout } = Bun.spawnSync(['gh', ...listing], quiet);
        if (exitCode === 0) id = ours(JSON.parse(stdout.toString()))?.id;
      }
      if (id !== undefined) Bun.spawnSync(['gh', 'run', 'cancel', `${id}`, '--repo', repo], quiet);
    }
    const gone = ['git', 'push', '--quiet', 'origin', '--delete', branch];
    if (Bun.spawnSync(gone, quiet).exitCode !== 0)
      warn(`left behind, if it got there: ${gone.join(' ')}`);
  });
  const pushed = await run(['git', 'push', 'origin', `${commit}:refs/heads/${branch}`], REPO_ROOT);
  if (pushed.code !== 0) {
    refused = true;
    fail(`git push exited ${pushed.code}, so nothing runs: ${pushed.stderr.trim()}`);
    process.exit(1);
  }

  let found: Run | undefined;
  for (let i = 0; found === undefined && i < LOOKS_FOR_RUN; i++) {
    if (i > 0) await Bun.sleep(POLL_MS);
    const started = ours(await gh<Listed>(listing));
    if (started === undefined) continue;
    id = started.id;
    found = { ...started, url: started.html_url };
  }
  if (found === undefined || id === undefined) {
    fail(
      `GitHub started no ${workflow} for ${branch}. Fix: see https://github.com/${repo}/actions`,
    );
    process.exit(1);
  }
  step(`${on}, ${commit.slice(0, 9)}: ${found.url}`);
  while (found.status !== 'completed') {
    await Bun.sleep(POLL_MS);
    const fields = ['--json', 'status,conclusion,url'];
    found = (await gh<Run>(['run', 'view', `${id}`, '--repo', repo, ...fields])) ?? found;
  }
  over = true;

  return { id, repo, url: found.url, conclusion: found.conclusion };
}

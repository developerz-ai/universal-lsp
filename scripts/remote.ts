#!/usr/bin/env bun
/**
 * bin/dev remote: one command on a GitHub runner, over this checkout as it is now.
 *
 * The commits and the uncommitted changes go to a branch of its own, `remote/<branch>/<id>`, as one
 * commit on top, with the command in .remote/. That push starts .github/workflows/remote.yml; this
 * waits for it, prints the end of the log, brings back what the command wrote to $OUT, deletes the
 * branch and exits as the command did. Your branch and index stay as they were. The id is new each
 * time, so nothing is ever pushed over, and what is deleted is this run's own.
 *
 * WHAT GOES IS PUBLIC, AND STAYS SO: GitHub serves a commit after its branch is gone. Trying what
 * is not committed is what this is for, so an edit of a tracked file goes, and is named before the
 * push. A file git does not know stays here until `git add` says it may go, an ignored one always,
 * and what looks like a secret, in any commit that origin has not, stops the push
 * (scripts/lib/looks-secret.ts).
 */
import { existsSync, mkdirSync } from 'node:fs';

import { cli, usageExit } from './lib/cli.ts';
import { run, stopOnSignals } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step, warn } from './lib/log.ts';
import { secretsIn } from './lib/looks-secret.ts';
import { scratchDir } from './lib/scratch.ts';

/** The trees main fills a compiler cache for (`fill` in scripts/lib/ci-plan.ts). */
const PRESETS = ['dev', 'asan', 'release'];
const WORKFLOW = 'remote.yml';
const SHOWN_LINES = 60;
/** A fake GitHub in a test answers at once. */
const POLL_MS = Number(process.env.ULSP_REMOTE_POLL_MS ?? 15_000);
/** GitHub starts a run for a push within seconds, or not at all. */
const LOOKS_FOR_RUN = 12;

const USAGE = 'bin/dev remote [--preset dev|asan|release] [--commit <branch>@<sha>] <command>';
const { args, values } = cli({
  usage: USAGE,
  about:
    'Runs the command, ONE quoted argument, on a GitHub runner, on your commits and uncommitted changes, with the\n' +
    "tree configured and main's compiler cache there; the next run has the objects of this one.\n" +
    'What it writes to $OUT comes back.\n' +
    '--commit  that commit, and nothing of this checkout: `bin/dev prove` runs a list of them\n' +
    'PUBLIC FOR GOOD: your commits, uncommitted changes, the command and its log. Deleting the branch, which this\n' +
    'does at the end, takes nothing back. It names what goes before it pushes. A file git does not know stays\n' +
    'here until you git add it, an ignored one always, and one that looks like a secret stops it.',
  valued: ['--preset', '--commit'],
  args: [1, 1],
});
const [command = ''] = args;
const preset = values['--preset'] ?? 'dev';
if (!PRESETS.includes(preset)) usageExit(`no preset '${preset}': ${PRESETS.join(', ')}`, USAGE);
if (command.trim() === '') usageExit('the command is empty', USAGE);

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

/** What runs: a commit of a branch, or the checkout as it is now on top of HEAD. */
const wanted = values['--commit'];
const [, ofBranch, sha] = /^(.+)@([0-9a-f]{7,40})$/.exec(wanted ?? '') ?? [];
if (wanted !== undefined) {
  if (ofBranch === undefined) usageExit(`--commit '${wanted}' is no <branch>@<sha>`, USAGE);
  const known = ['git', 'merge-base', '--is-ancestor', `${sha}^{commit}`, `refs/heads/${ofBranch}`];
  if ((await run(known, REPO_ROOT)).code !== 0)
    usageExit(`${sha} is no commit of ${ofBranch}, as this clone has them`, USAGE);
}
const start = sha ?? 'HEAD';

/** The checkout, or that commit, as a commit on `start`, made in an index of its own. */
async function snapshot(branch: string): Promise<string> {
  using scratch = scratchDir('ulsp-remote-');
  const GIT_INDEX_FILE = `${scratch.dir}/index`;
  if (sha !== undefined) await git(['read-tree', sha], { GIT_INDEX_FILE });
  else {
    await Bun.write(
      GIT_INDEX_FILE,
      Bun.file(await git(['rev-parse', '--path-format=absolute', '--git-path', 'index'])),
    );
    await git(['add', '--update'], { GIT_INDEX_FILE });
  }
  for (const [name, text] of [
    ['run.sh', command],
    ['preset', preset],
  ] as const) {
    const path = `${scratch.dir}/${name}`;
    await Bun.write(path, `${text}\n`);
    const blob = await git(['hash-object', '-w', '--no-filters', path]);
    const entry = `100644,${blob},.remote/${name}`;
    await git(['update-index', '--add', '--cacheinfo', entry], { GIT_INDEX_FILE });
  }
  const tree = await git(['write-tree'], { GIT_INDEX_FILE });
  // The branch too: two runs of one second would else be one commit, and one run on GitHub.
  const message = ['-m', `bin/dev remote: ${command}`, '-m', branch];
  return git(['commit-tree', tree, '-p', start, ...message]);
}

/** Says what the push of `commit` makes public, and stops at what must not be. */
async function announce(commit: string) {
  // Asked of origin: a tracking ref here says what a branch held once, and may still name one that
  // was taken down for what was in it. Fetched by commit, which changes no ref of yours.
  // And asked where a push goes, which need not be where it fetches from.
  const [to = '', ...more] = (await git(['remote', 'get-url', '--push', '--all', 'origin'])).split(
    '\n',
  );
  if (more.length > 0)
    throw new Error(
      `origin is pushed to ${more.length + 1} places, and what each has is not one answer. ` +
        'Leave it one: git remote set-url --delete --push origin <the other>',
    );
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
    `goes public, for good: the command and its log, ${commits} commit(s) origin does not have, ` +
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

const left = (await git(['ls-files', '--others', '--exclude-standard']))
  .split('\n')
  .filter(Boolean);
if (left.length > 0 && sha === undefined)
  warn(
    `${left.length} file(s) git does not know stay here: ${left.slice(0, 5).join(', ')}` +
      `${left.length > 5 ? ', …' : ''}. If they may be public: git add`,
  );

const own = ofBranch ?? (await git(['rev-parse', '--abbrev-ref', 'HEAD']));
const from = own === 'HEAD' ? await git(['rev-parse', '--short', 'HEAD']) : own;
const branch = `remote/${from}/${crypto.randomUUID().slice(0, 8)}`;
const commit = await snapshot(branch);
await announce(commit);

// Not by the workflow's name: GitHub knows one by name only once main has it.
const runs = ['run', 'list', '--commit', commit];
let over = false;
let refused = false;
// However this ends, Ctrl-C included, no branch stays and nothing runs for nobody.
stopOnSignals();
process.once('exit', () => {
  if (refused) return;
  const quiet = { cwd: REPO_ROOT, stderr: 'ignore' } as const;
  if (!over) {
    // Asked again: it may have started since the last look.
    const listed = ['gh', ...runs, '--json', 'databaseId', '--jq', '.[].databaseId'];
    const id = Bun.spawnSync(listed, quiet).stdout.toString().trim();
    if (id !== '') Bun.spawnSync(['gh', 'run', 'cancel', id], quiet);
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

interface Run {
  databaseId: number;
  status: string;
  conclusion: string;
  url: string;
}
const look = async () =>
  (await gh<Run[]>([...runs, '--json', 'databaseId,status,conclusion,url']))?.[0];
let found: Run | undefined;
for (let i = 0; found === undefined && i < LOOKS_FOR_RUN; i++) {
  if (i > 0) await Bun.sleep(POLL_MS);
  found = await look();
}
if (found === undefined) {
  fail(`GitHub started no ${WORKFLOW} for ${branch}. Fix: see the Actions page of the repository`);
  process.exit(1);
}
const id = found.databaseId;
step(`${preset} tree, ${commit.slice(0, 9)}: ${found.url}`);
while (found.status !== 'completed') {
  await Bun.sleep(POLL_MS);
  found = (await look()) ?? found;
}
over = true;

const out = `${REPO_ROOT}/tmp/remote/${id}`;
mkdirSync(out, { recursive: true });
const download = ['gh', 'run', 'download', String(id), '-n', 'out', '-D', out];
const got = await run(download, REPO_ROOT);
const log = `${out}/log.txt`;
const back = got.code === 0 && existsSync(log);
if (back) {
  const lines = (await Bun.file(log).text()).trimEnd().split('\n');
  console.log(lines.slice(-SHOWN_LINES).join('\n'));
  if (lines.length > SHOWN_LINES) console.log(`   the ${lines.length} lines: ${log}`);
}
if (found.conclusion === 'success') {
  if (back) {
    ok(`done; what it wrote to $OUT is in ${out}`);
    process.exit(0);
  }
  fail(`it passed, but what it wrote did not come back: ${got.stderr.trim()}`);
  console.error(`   Fix: ${download.join(' ')}`);
  process.exit(1);
}
if (!back)
  warn(`nothing came back, so it may not have come to the command: gh run view ${id} --log-failed`);
fail(`${found.conclusion}: ${found.url}${back ? `\n   its log: ${log}` : ''}`);
// The command's own status, unless it passed and a step after it failed.
const status = Bun.file(`${out}/exit-code`);
process.exit(((await status.exists()) && Number(await status.text())) || 1);

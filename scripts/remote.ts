#!/usr/bin/env bun
/**
 * bin/dev remote: one command on a GitHub runner, over this checkout as it is now.
 *
 * The commits and the uncommitted changes go to a branch of its own, `remote/<branch>`, as one
 * commit on top, with the command in .remote/. That push starts .github/workflows/remote.yml; this
 * waits for it, prints the end of the log, brings back what the command wrote to $OUT, deletes the
 * branch and exits as the command did. Your branch and index stay as they were.
 *
 * The snapshot and the log are as public as the repository. So a file git does not know is left
 * out and named: `git add` is what says it may go.
 */
import { existsSync, mkdirSync } from 'node:fs';

import { cli, usageExit } from './lib/cli.ts';
import { run, runOrThrow, stopOnSignals } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step, warn } from './lib/log.ts';
import { scratchDir } from './lib/scratch.ts';

/** The trees main fills a compiler cache for (`fill` in scripts/lib/ci-plan.ts). */
const PRESETS = ['dev', 'asan', 'release'];
const WORKFLOW = 'remote.yml';
const SHOWN_LINES = 60;
/** A fake GitHub in a test answers at once. */
const POLL_MS = Number(process.env.ULSP_REMOTE_POLL_MS ?? 15_000);
/** GitHub starts a run for a push within seconds, or not at all. */
const LOOKS_FOR_RUN = 12;

const USAGE = 'bin/dev remote [--preset dev|asan|release] <command>';
const { args, values } = cli({
  usage: USAGE,
  about:
    'Runs the command, ONE quoted argument, on a GitHub runner, on your commits and uncommitted changes, with the\n' +
    "tree configured and main's compiler cache there; the next run has the objects of this one.\n" +
    'What it writes to $OUT comes back. PUBLIC, the log too: a file git does not know stays here.',
  valued: ['--preset'],
  args: [1, 1],
});
const [command = ''] = args;
const preset = values['--preset'] ?? 'dev';
if (!PRESETS.includes(preset)) usageExit(`no preset '${preset}': ${PRESETS.join(', ')}`, USAGE);
if (command.trim() === '') usageExit('the command is empty', USAGE);

const git = async (argv: string[], env: Record<string, string> = {}) => {
  const res = await run(['git', ...argv], REPO_ROOT, { ...process.env, ...env });
  if (res.code !== 0) throw new Error(`git ${argv[0]} exited ${res.code}: ${res.stderr.trim()}`);
  return res.stdout.trim();
};
const gh = async <T>(argv: string[]): Promise<T | undefined> => {
  const res = await run(['gh', ...argv], REPO_ROOT);
  if (res.code !== 0) warn(`gh ${argv.slice(0, 2).join(' ')}: ${res.stderr.trim()}`);
  return res.code === 0 ? (JSON.parse(res.stdout) as T) : undefined;
};

/** The checkout as a commit on HEAD, made in an index of its own. */
async function snapshot(): Promise<string> {
  using scratch = scratchDir('ulsp-remote-');
  const GIT_INDEX_FILE = `${scratch.dir}/index`;
  await Bun.write(
    GIT_INDEX_FILE,
    Bun.file(await git(['rev-parse', '--path-format=absolute', '--git-path', 'index'])),
  );
  await git(['add', '--update'], { GIT_INDEX_FILE });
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
  return git(['commit-tree', tree, '-p', 'HEAD', '-m', `bin/dev remote: ${command}`]);
}

const left = (await git(['ls-files', '--others', '--exclude-standard']))
  .split('\n')
  .filter(Boolean);
if (left.length > 0)
  warn(
    `${left.length} file(s) git does not know stay here: ${left.slice(0, 5).join(', ')}` +
      `${left.length > 5 ? ', …' : ''}. If they may be public: git add`,
  );

const own = await git(['rev-parse', '--abbrev-ref', 'HEAD']);
const branch = `remote/${own === 'HEAD' ? await git(['rev-parse', '--short', 'HEAD']) : own}`;
const commit = await snapshot();

// Not by the workflow's name: GitHub knows one by name only once main has it.
const runs = ['run', 'list', '--commit', commit];
let over = false;
// However this ends, Ctrl-C included, no branch stays and nothing runs for nobody.
stopOnSignals();
process.once('exit', () => {
  const quiet = { cwd: REPO_ROOT, stderr: 'ignore' } as const;
  if (!over) {
    // Asked again: it may have started since the last look.
    const listed = ['gh', ...runs, '--json', 'databaseId', '--jq', '.[].databaseId'];
    const id = Bun.spawnSync(listed, quiet).stdout.toString().trim();
    if (id !== '') Bun.spawnSync(['gh', 'run', 'cancel', id], quiet);
  }
  const gone = ['git', 'push', '--quiet', 'origin', '--delete', branch];
  if (Bun.spawnSync(gone, quiet).exitCode !== 0) warn(`left behind: ${gone.join(' ')}`);
});
// Over what a killed run may have left there: nobody works on it.
await runOrThrow(
  ['git', 'push', '--quiet', 'origin', `+${commit}:refs/heads/${branch}`],
  REPO_ROOT,
);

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
const got = await run(['gh', 'run', 'download', String(id), '-n', 'out', '-D', out], REPO_ROOT);
const log = `${out}/log.txt`;
if (got.code === 0 && existsSync(log)) {
  const lines = (await Bun.file(log).text()).trimEnd().split('\n');
  console.log(lines.slice(-SHOWN_LINES).join('\n'));
  if (lines.length > SHOWN_LINES) console.log(`   the ${lines.length} lines: ${log}`);
} else warn(`it never came to the command: gh run view ${id} --log-failed`);
if (found.conclusion === 'success') ok(`done; what it wrote to $OUT is in ${out}`);
else fail(`${found.conclusion}: ${found.url}`);
process.exit(found.conclusion === 'success' ? 0 : 1);

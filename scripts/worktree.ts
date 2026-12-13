#!/usr/bin/env bun
/**
 * bin/dev worktree: a second branch in flight, always under .claude/worktrees/ of the
 * main checkout (a copy beside the repository is one nobody finds again). `rm`
 * deletes one only when nothing in it would be lost (scripts/lib/worktree-rm.ts).
 */
import { existsSync, mkdirSync, realpathSync } from 'node:fs';

import { buildTrees } from './lib/clean.ts';
import { cli, usageExit } from './lib/cli.ts';
import { run, runOrThrow } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { dim, fail, ok, step, warn } from './lib/log.ts';
import { lockTree } from './lib/tree-lock.ts';
import {
  findWorktree,
  HOME,
  type Judgement,
  judgeRemoval,
  ownWorktrees,
} from './lib/worktree-rm.ts';
import { MAIN_REF, mainCommit, mergedPrs, type Worktree } from './lib/worktrees.ts';

const USAGE = 'bin/dev worktree add <branch> | list | rm <name> [--dry-run]';
const { args, switches } = cli({
  usage: USAGE,
  about:
    `add   check <branch> out under ${HOME}/: the local one, origin's, or a new one from main\n` +
    'list  every worktree there, and what keeps it\n' +
    'rm    say what would be deleted and why nothing is lost, then delete it; its branch stays.\n' +
    '      Refused when a file or a commit would be lost. --dry-run deletes nothing',
  switches: ['--dry-run'],
  args: [1, 2],
});
const [command, name] = args;
const { main, own } = await ownWorktrees(REPO_ROOT);

function stop(message: string): never {
  fail(message);
  process.exit(1);
}

async function add(branch: string) {
  const git = (...argv: string[]) => run(['git', ...argv], REPO_ROOT);
  const exists = async (ref: string) =>
    (await git('show-ref', '--verify', '--quiet', ref)).code === 0;
  if ((await git('check-ref-format', '--branch', branch)).code !== 0 || branch.startsWith('-'))
    stop(`'${branch}' is not a branch name git accepts`);
  const home = `${main}/${HOME}`;
  const dir = `${home}/${branch.replaceAll('/', '-')}`;
  if (existsSync(dir)) stop(`${dir} exists already`);
  mkdirSync(home, { recursive: true });
  if (realpathSync(home) !== home) stop(`${home} is a link to ${realpathSync(home)}`);

  // From today's main, not the one fetched last week.
  const fetched = await git('fetch', '--quiet', 'origin');
  if (fetched.code !== 0) warn(`using the last fetch: ${fetched.stderr.trim().split('\n')[0]}`);
  let from: string[];
  if (await exists(`refs/heads/${branch}`)) from = [dir, branch];
  else if (await exists(`refs/remotes/origin/${branch}`))
    from = ['--track', '-b', branch, dir, `origin/${branch}`];
  else if ((await mainCommit(REPO_ROOT)) === null)
    stop(`${MAIN_REF} does not exist to start ${branch} from. Run: git fetch origin main`);
  else from = ['--no-track', '-b', branch, dir, MAIN_REF];
  await runOrThrow(['git', 'worktree', 'add', ...from], REPO_ROOT);
  ok(`${branch} is in ${dir}. Next: cd ${dir} && bin/setup`);
}

/** gh is slow and only a squash merge needs it: ask when the commits are all that keeps it. */
async function judge(wt: Worktree): Promise<Judgement> {
  const judged = await judgeRemoval(REPO_ROOT, wt, []);
  if (judged.keep === null || !judged.unmerged) return judged;
  const merged = await mergedPrs(REPO_ROOT);
  if (merged.problem) warn(`squash merges not detected: ${merged.problem}`);
  return judgeRemoval(REPO_ROOT, wt, merged.prs);
}

async function list() {
  for (const wt of own) {
    console.log(
      `${wt.path.slice(main.length + 1)}  ${wt.branch ?? `detached ${wt.head.slice(0, 7)}`}`,
    );
    const judged = await judge(wt);
    console.log(dim(`   ${judged.keep ?? `can go: ${judged.proof[1]}`}`));
  }
  if (own.length === 0) ok(`no worktree under ${HOME}`);
}

async function rm(wanted: string, dry: boolean) {
  const wt = findWorktree(main, own, wanted);
  if (typeof wt === 'string') stop(wt);
  const allowed = async () => {
    const judged = await judge(wt);
    if (judged.keep !== null) stop(`kept ${wt.path}: ${judged.keep}. Nothing was deleted`);
    return judged;
  };
  const { proof, output } = await allowed();
  step(`${dry ? 'would delete' : 'deleting'} ${wt.path}`);
  for (const line of proof) console.log(`   ${line}`);
  if (output.length > 0) console.log(`   with it goes build output: ${output.join(' ')}`);
  if (wt.branch) console.log(`   branch ${wt.branch} stays`);
  if (dry) return ok('dry run: nothing was deleted');

  // Nobody is building in it, and nothing changed while we waited for that.
  const typed = `bin/dev worktree rm ${wanted}`;
  for (const tree of buildTrees(wt.path).trees) await lockTree(tree, typed, wt.path);
  await allowed();
  // No --force: git checks for modified and untracked files once more.
  await runOrThrow(['git', 'worktree', 'remove', wt.path], REPO_ROOT);
  ok(`deleted ${wt.path}`);
}

const dry = switches.has('--dry-run');
if (command === 'rm' && name !== undefined) await rm(name, dry);
else if (dry) usageExit('--dry-run is for rm', USAGE);
else if (command === 'list' && name === undefined) await list();
else if (command === 'add' && name !== undefined) await add(name);
else usageExit(`cannot read '${args.join(' ')}'`, USAGE);

#!/usr/bin/env bun
/**
 * bin/dev worktree: a second branch in flight, always under .claude/worktrees/ of the
 * main checkout (a copy beside the repository is one nobody finds again). `rm` frees its
 * build output and puts the rest aside (scripts/lib/worktree-rm.ts).
 */
import { existsSync, mkdirSync, realpathSync } from 'node:fs';
import { cli, usageExit } from './lib/cli.ts';
import { run, runOrThrow, shellWord } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { dim, fail, ok, step, warn } from './lib/log.ts';
import { lockCheckout } from './lib/tree-lock.ts';
import {
  changed,
  disposable,
  dispose,
  findWorktree,
  HOME,
  inUse,
  ownWorktrees,
  workingDirs,
} from './lib/worktree-rm.ts';
import { MAIN_REF, mainCommit, moveWorktree, QUARANTINE } from './lib/worktrees.ts';

const USAGE = 'bin/dev worktree add <branch> [--from <branch>] | list | rm <name> [--dry-run]';
const { args, switches, values } = cli({
  usage: USAGE,
  about:
    `add   check <branch> out under ${HOME}/: the local one, origin's, or a new one from main.\n` +
    '      --from <branch> starts a new one there: a workstream, from the branch it goes into\n' +
    'list  every worktree there or put aside, and which are in use\n' +
    'rm    delete its build trees, node_modules/ and .cache/clangd/, EVERYTHING in them included, and\n' +
    `      move the rest to ${QUARANTINE}/. No other file and no commit is deleted,\n` +
    '      and nothing at all while a tracked file has changes.\n' +
    '      Refused while somebody uses it. --dry-run changes nothing',
  switches: ['--dry-run'],
  valued: ['--from'],
  args: [1, 2],
});
const [command, name] = args;
const { main, own } = await ownWorktrees(REPO_ROOT);

function stop(message: string): never {
  fail(message);
  process.exit(1);
}

async function add(branch: string, start?: string) {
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
  /** The branch as this clone has it, else as origin does. */
  const refOf = async (of: string) => {
    for (const ref of [`refs/heads/${of}`, `refs/remotes/origin/${of}`])
      if (await exists(ref)) return ref;
    return undefined;
  };
  let from: string[];
  if (start !== undefined) {
    if ((await refOf(branch)) !== undefined)
      stop(`${branch} exists already, so it cannot start from ${start}`);
    const ref = await refOf(start);
    if (ref === undefined) stop(`no branch '${start}', here or on origin, to start ${branch} from`);
    from = ['--no-track', '-b', branch, dir, ref];
  } else if (await exists(`refs/heads/${branch}`)) from = [dir, branch];
  else if (await exists(`refs/remotes/origin/${branch}`))
    from = ['--track', '-b', branch, dir, `refs/remotes/origin/${branch}`];
  else if ((await mainCommit(REPO_ROOT)) === null)
    stop(`${MAIN_REF} does not exist to start ${branch} from. Run: git fetch origin main`);
  else from = ['--no-track', '-b', branch, dir, MAIN_REF];
  await runOrThrow(['git', 'worktree', 'add', ...from], REPO_ROOT);
  if (existsSync(`${dir}/package.json`)) {
    const install = await run(['bun', 'install', '--frozen-lockfile'], dir);
    if (install.code !== 0)
      warn(`bun install failed there, and \`bin/check\` will try again: ${install.stderr.trim()}`);
  }
  ok(
    `${branch} is in ${dir}, ready to read, write and test scripts in. bin/dev build and test configure ` +
      'their tree themselves; clangd wants bin/setup first',
  );
}

const forGood = (path: string) =>
  `to delete it for good, with every file and unsaved commit in it: git worktree remove --force ${shellWord(path)}`;
const putAside = (path: string) => path.startsWith(`${main}/${QUARANTINE}/`);

function list() {
  const dirs = workingDirs();
  for (const wt of own) {
    const name = wt.branch ?? `detached ${wt.head.slice(0, 7)}`;
    const state = inUse(REPO_ROOT, wt, dirs) ?? (putAside(wt.path) ? 'put aside' : 'not in use');
    console.log(`${wt.path.slice(main.length + 1)}  ${name}  ${dim(state)}`);
  }
  if (own.length === 0) ok(`no worktree under ${HOME}`);
}

async function rm(wanted: string, dry: boolean) {
  const wt = findWorktree(main, own, wanted);
  if (typeof wt === 'string') stop(wt);
  const { path } = wt;
  if (putAside(path)) stop(`${path} is put aside already; ${forGood(path)}`);
  const dirs = workingDirs();
  const busy = inUse(REPO_ROOT, wt, dirs);
  if (busy !== null) stop(`kept ${path}: ${busy}`);
  if (dirs === null) warn('not checked on this system: processes that work inside it');
  const to = `${main}/${QUARANTINE}/${path.slice(`${main}/${HOME}/`.length)}`;
  if (existsSync(to)) stop(`kept ${path}: ${to} exists already; ${forGood(to)}`);

  using _lock = dry ? undefined : hold(path);
  const going = await deletable(path);
  for (const { dir } of going)
    step(`${dry ? 'would delete' : 'will delete'} ${path}/${dir}, with everything in it`);
  if (!dry) {
    const problem = await moveWorktree(REPO_ROOT, path, to);
    if (problem !== null) stop(`${path} stays, and nothing was deleted: ${problem}`);
  }
  ok(`${dry ? 'would move' : 'moved'} ${path} to ${to}`);
  // Only now: a move that fails deletes nothing, and nobody saves at the old path any more.
  // Asked again: the last look was before the move.
  const still = dry || (await changed(to)).length === 0;
  if (!still && going.length > 0) warn('a tracked file changed just now, so nothing is deleted');
  for (const one of dry || !still ? [] : going) {
    try {
      dispose(to, one);
    } catch (error) {
      warn(`could not delete ${to}/${one.dir}: ${(error as Error).message}. Nothing else is lost`);
      process.exitCode = 1;
    }
  }
  console.log(
    '   Its branch, commits, and changed, untracked and other ignored files are all kept.\n' +
      `   ${forGood(to)}`,
  );
}

/** What may be deleted: nothing in a worktree with changes, for they may lie anywhere. */
async function deletable(path: string) {
  const going = await disposable(path);
  const changes = going.length > 0 ? await changed(path) : [];
  if (changes.length === 0) return going;
  const more = changes.length > 3 ? ` and ${changes.length - 3} more` : '';
  warn(
    `${changes.slice(0, 3).join(', ')}${more} changed, so nothing is deleted and everything moves. To free the space of ` +
      'the build trees too, commit or restore first',
  );
  return [];
}

function hold(path: string) {
  const lock = lockCheckout(path);
  return typeof lock === 'string' ? stop(`kept ${path}: ${lock}`) : lock;
}

const dry = switches.has('--dry-run');
// Before any command acts: an option it does not have is no wish to run it without.
if (dry && command !== 'rm') usageExit('--dry-run is for rm', USAGE);
if (values['--from'] !== undefined && command !== 'add') usageExit('--from is for add', USAGE);
if (command === 'rm' && name !== undefined) await rm(name, dry);
else if (command === 'list' && name === undefined) list();
else if (command === 'add' && name !== undefined) await add(name, values['--from']);
else usageExit(`cannot read '${args.join(' ')}'`, USAGE);

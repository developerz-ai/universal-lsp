/**
 * One build at a time in a repository, over all of its worktrees. A build and a suite take every
 * core each: ten worktrees that built at once lost 64% of the machine to its host, and indexed in
 * 385 s what takes 21. So bin/dev and bin/check take turns, and the second one waits, naming the
 * first and the machine that is free, `bin/dev remote`.
 *
 * It is a flock like that of a tree (tree-lock.ts): in `tmp/locks/turn` of the main checkout,
 * dropped by the kernel when its holder dies, and handed to ninja with the tree's. On a machine
 * where nothing else builds, as in CI, nobody ever waits. A build in a clone of its own, or by a
 * bare cmake, is not seen.
 *
 * THE ORDER: the tree first, then the turn, and both given back together. Who has the turn waits
 * for nothing more, so a program that `bin/dev run` started from a tree, for hours, holds up who
 * needs that tree and nobody else.
 */
import { readFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';

import { shellWord } from './cmd.ts';
import { REPO_ROOT } from './git.ts';
import { warn } from './log.ts';
import {
  held,
  hold,
  lockPath,
  lockTree,
  NOTHING,
  type TreeLock,
  TreeLockError,
} from './tree-lock.ts';

/** No tree's lock file: those end in `.lock`. */
const TURN = 'turn';
/** Percent of the last ten seconds that something waited for a CPU, from which on we say so. */
const BUSY = 60;

const textOf = (path: string) => {
  try {
    return readFileSync(path, 'utf8');
  } catch {
    return null; // No such file here: macOS, an old kernel, or a `.git` that is a directory.
  }
};

/** The checkout that `root` is a worktree of; `root` itself when it is none. */
export function mainCheckout(root: string): string {
  const [, git] =
    /^gitdir: (.+?)[\\/]worktrees[\\/][^\\/]+\s*$/.exec(textOf(join(root, '.git')) ?? '') ?? [];
  return git !== undefined && basename(git) === '.git' ? dirname(resolve(root, git)) : root;
}

/** `argv` as a command that runs it on a GitHub runner, in the tree it is about. */
export function onRunner(argv: string[]): string {
  const preset = ['asan', 'release'].find((name) => argv.includes(name));
  const command = shellWord(argv.map(shellWord).join(' '));
  return `bin/dev remote ${preset === undefined ? '' : `--preset ${preset} `}${command}`;
}

/** How many percent of the last ten seconds something waited for a CPU (/proc/pressure/cpu). */
export const pressureOf = (psi: string | null) =>
  Math.floor(Number(/^some avg10=(\d+(?:\.\d+)?)/m.exec(psi ?? '')?.[1] ?? 0));

/**
 * Wait for this repository's turn to build and hold it. `what` is the command without its
 * arguments: others read it, and an argument can be a credential. `elsewhere` runs the same on
 * another machine, where that can be done.
 */
export async function takeTurn(
  what: string,
  elsewhere?: string,
  root: string = REPO_ROOT,
): Promise<TreeLock> {
  if (process.platform === 'win32') return NOTHING; // lockTree has said that nothing is locked.
  const main = mainCheckout(root);
  if (held().includes(lockPath(main, TURN))) return NOTHING;
  const instead = elsewhere === undefined ? '' : `.\n   Not here, and now: ${elsewhere}`;
  let waited = false;
  const lock = await hold(
    main,
    TURN,
    `${what} in ${basename(root)}`,
    (who) => {
      waited = true;
      return `one build at a time in this repository: it is the turn of ${who}`;
    },
    instead,
  );
  const busy = waited ? 0 : pressureOf(textOf('/proc/pressure/cpu'));
  if (busy >= BUSY)
    warn(`this machine is busy: ${busy}% of the time something waits for a CPU${instead}`);
  return lock;
}

/** Wait for `build/<tree>` and for the turn to build, and hold both. */
export async function lockBuild(
  tree: string,
  what: string,
  elsewhere?: string,
  root: string = REPO_ROOT,
): Promise<TreeLock> {
  const mine = held();
  const main = mainCheckout(root);
  if (mine.includes(lockPath(main, TURN)) && !mine.includes(lockPath(root, `${tree}.lock`)))
    throw new TreeLockError(
      `build/${tree} is asked for with the turn in hand, and everybody would wait with us. ` +
        'Fix: give the step that starts this command no tree of its own (GateStep.tree)',
    );
  const lock = await lockTree(tree, what, root);
  const turn = await takeTurn(what, elsewhere, root);
  return {
    fds: [...lock.fds, ...turn.fds],
    [Symbol.dispose]() {
      turn[Symbol.dispose]();
      lock[Symbol.dispose]();
    },
  };
}

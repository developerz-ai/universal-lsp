#!/usr/bin/env bun
/**
 * bin/dev clean: delete build trees, or whatever has gone stale. It deletes only what
 * it can tell the build made (scripts/lib/clean.ts) and names what it leaves.
 */
import { existsSync, lstatSync, readdirSync, readlinkSync, rmdirSync, unlinkSync } from 'node:fs';

import { buildTrees, touched, treeUsed } from './lib/build-trees.ts';
import {
  CleanError,
  checkLogs,
  daysSince,
  isGateLog,
  removeBuildTree,
  STALE_DAYS,
  some,
  treePath,
  WHOLE,
} from './lib/clean.ts';
import { cli, usageExit } from './lib/cli.ts';
import { REPO_ROOT } from './lib/git.ts';
import { dim, fail, ok, warn } from './lib/log.ts';
import { presetNames } from './lib/presets.ts';
import { lockTree } from './lib/tree-lock.ts';

const USAGE = 'bin/dev clean [preset | --all | --stale] [--dry-run]';
const whole = `${WHOLE.join('/ and ')}/ whole`;
const { args, switches } = cli({
  usage: USAGE,
  about:
    'Delete build/<preset> (default dev), or every build tree (--all). ccache keeps the objects.\n' +
    `It deletes the files a build is known to make, and ${whole}. Others stay, and are named.\n` +
    `--stale deletes the build trees and gate logs unused for ${STALE_DAYS} days.\n` +
    '--dry-run says what would go, and deletes nothing.',
  switches: ['--all', '--stale', '--dry-run'],
  args: [0, 1],
});
const dry = switches.has('--dry-run');
const modes = [args[0], ...['--all', '--stale'].filter((flag) => switches.has(flag))].filter(
  Boolean,
);
if (modes.length > 1) usageExit(`${modes.join(' and ')} together`, USAGE);

/** Clean one tree once nobody builds in it; with `onlyStale`, if it is still stale by then. */
async function removeTree(name: string, onlyStale = false) {
  const path = treePath(REPO_ROOT, name);
  // Before the first look: during a first configure it is no build tree yet.
  using _lock = dry ? undefined : await lockTree(name, 'bin/dev clean');
  const days = daysSince(treeUsed(path));
  if (onlyStale && days < STALE_DAYS)
    return ok(`kept build/${name}: it was used while this waited for it`);
  const left = removeBuildTree(REPO_ROOT, name, dry);
  if (left === null) return ok(`build/${name} is already absent`);
  const age = onlyStale ? `, unused for ${days} days` : '';
  ok(`${dry ? 'would remove' : 'removed'} build/${name} ${dim(`(${whole}${age})`)}`);
  if (left.length > 0)
    warn(`${dry ? 'would leave' : 'left'} in build/${name}, as no build made it: ${some(left)}`);
}

async function stale() {
  const trees = existsSync(`${REPO_ROOT}/build`) ? buildTrees(REPO_ROOT).trees : [];
  const old = trees.filter(
    (name) => daysSince(treeUsed(`${REPO_ROOT}/build/${name}`)) >= STALE_DAYS,
  );
  for (const name of old) await removeTree(name, true);
  let logs = 0;
  for (const path of checkLogs(REPO_ROOT)) {
    // Judged as it goes: another file may have its name since the run began.
    if (!isGateLog(path) || daysSince(touched(path)) < STALE_DAYS) continue;
    if (!dry) unlinkSync(path);
    logs += 1;
  }
  if (logs > 0) ok(`${dry ? 'would remove' : 'removed'} ${logs} old gate log(s) in tmp/check`);
  if (old.length + logs === 0) ok('nothing is stale. Where the space goes: bin/dev disk');
}

async function all() {
  const build = `${REPO_ROOT}/build`;
  if (lstatSync(build, { throwIfNoEntry: false })?.isSymbolicLink()) {
    const target = readlinkSync(build);
    if (!dry) unlinkSync(build);
    return ok(`${dry ? 'would remove' : 'removed'} the link build; ${target} is untouched`);
  }
  const { trees, others } = buildTrees(REPO_ROOT);
  for (const name of trees) await removeTree(name);
  if (others.length > 0) warn(`left in build/, not CMake's: ${others.join(', ')}`);
  if (trees.length === 0) ok('no build tree to remove');
  // Only when empty: whatever was left, or configured meanwhile, keeps it.
  if (!dry && existsSync(build) && readdirSync(build).length === 0) rmdirSync(build);
}

async function preset(name: string) {
  const known = await presetNames();
  if (!known.includes(name) && !existsSync(`${REPO_ROOT}/build/${name}`))
    usageExit(
      `no preset or build tree "${name}": CMakePresets.json has ${known.join(', ')}`,
      USAGE,
    );
  await removeTree(name);
}

try {
  if (switches.has('--stale')) await stale();
  else if (switches.has('--all')) await all();
  else await preset(args[0] ?? 'dev');
} catch (error) {
  if (!(error instanceof CleanError)) throw error;
  fail(error.message);
  process.exit(1);
}

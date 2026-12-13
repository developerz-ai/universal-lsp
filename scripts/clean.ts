#!/usr/bin/env bun
/**
 * bin/dev clean: delete build trees, or whatever has gone stale. A tree goes whole, with
 * everything in it; what is no build tree stays, and is named (scripts/lib/clean.ts).
 */
import { existsSync, lstatSync, readlinkSync, unlinkSync } from 'node:fs';

import { buildTrees, touched, treeUsed } from './lib/build-trees.ts';
import {
  CleanError,
  checkLogs,
  daysSince,
  finishLeftover,
  isGateLog,
  removeBuildTree,
  removeIfEmpty,
  STALE_DAYS,
  treePath,
} from './lib/clean.ts';
import { cli, usageExit } from './lib/cli.ts';
import { REPO_ROOT } from './lib/git.ts';
import { dim, fail, ok, warn } from './lib/log.ts';
import { presetNames } from './lib/presets.ts';
import { lockTree } from './lib/tree-lock.ts';

const USAGE = 'bin/dev clean [preset | --all | --stale] [--dry-run]';
const { args, switches } = cli({
  usage: USAGE,
  about:
    'Delete build/<preset> (default dev), or every build tree (--all). ccache keeps the objects.\n' +
    'EVERYTHING inside a build tree goes, your own notes and files too. What is in build/ but is\n' +
    'no build tree stays, and is named.\n' +
    `--stale deletes the build trees and gate logs unused for ${STALE_DAYS} days. It and --all also\n` +
    'finish what a clean that was killed left as build/.removing-*.\n' +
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
  if (!removeBuildTree(REPO_ROOT, name, dry)) return ok(`build/${name} is already absent`);
  const age = onlyStale ? `, unused for ${days} days` : '';
  ok(`${dry ? 'would remove' : 'removed'} build/${name} ${dim(`(everything in it${age})`)}`);
}

/** What earlier runs that were killed left half deleted. */
function finish(leftovers: string[]) {
  for (const entry of leftovers) {
    const done = finishLeftover(REPO_ROOT, entry, dry);
    const what = `build/${entry}, which a clean left half deleted`;
    if (done) ok(`${dry ? 'would remove' : 'removed'} ${what}`);
    else if (existsSync(`${REPO_ROOT}/build/${entry}`))
      warn(`kept ${what}: its process still runs`);
  }
}

async function stale() {
  const { trees, leftovers, others } = buildTrees(REPO_ROOT);
  const old = trees.filter(
    (name) => daysSince(treeUsed(`${REPO_ROOT}/build/${name}`)) >= STALE_DAYS,
  );
  for (const name of old) await removeTree(name, true);
  finish(leftovers);
  const unknown = others.filter((name) => name.startsWith('.removing-'));
  if (unknown.length > 0)
    warn(`left in build/: ${unknown.join(', ')}. Its CMake cache is gone: look, then delete it`);
  let logs = 0;
  for (const path of checkLogs(REPO_ROOT)) {
    // Judged as it goes: another file may have its name since the run began.
    if (daysSince(touched(path)) < STALE_DAYS || !isGateLog(path)) continue;
    if (!dry) unlinkSync(path);
    logs += 1;
  }
  if (logs > 0) ok(`${dry ? 'would remove' : 'removed'} ${logs} old gate log(s) in tmp/check`);
  if (old.length + logs + leftovers.length + unknown.length === 0)
    ok('nothing is stale. Where the space goes: bin/dev disk');
}

async function all() {
  const build = `${REPO_ROOT}/build`;
  if (lstatSync(build, { throwIfNoEntry: false })?.isSymbolicLink()) {
    const target = readlinkSync(build);
    if (!dry) unlinkSync(build);
    return ok(`${dry ? 'would remove' : 'removed'} the link build; ${target} is untouched`);
  }
  const { trees, leftovers, others } = buildTrees(REPO_ROOT);
  for (const name of trees) await removeTree(name);
  finish(leftovers);
  if (others.length > 0) warn(`left in build/, not CMake's: ${others.join(', ')}`);
  if (trees.length + leftovers.length === 0) ok('no build tree to remove');
  // Only when empty: whatever was left, or configured meanwhile, keeps it.
  if (!dry) removeIfEmpty(build);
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

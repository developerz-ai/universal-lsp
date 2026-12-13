#!/usr/bin/env bun
/**
 * bin/dev clean: delete build trees, or whatever has gone stale. It deletes only what
 * it can tell the build made (scripts/lib/clean.ts) and names what it leaves.
 */
import { existsSync, lstatSync, readlinkSync, rmSync, unlinkSync } from 'node:fs';
import { basename } from 'node:path';

import { buildTrees, CleanError, findStale, removeBuildTree, STALE_DAYS } from './lib/clean.ts';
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
    'A tree that holds a file no build made is kept, and the file named.\n' +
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

/** Delete one tree once nobody builds in it; with `onlyStale`, if it is still stale by then. */
async function removeTree(name: string, onlyStale = false) {
  // Refused or absent: say so now, not after waiting for the tree.
  if (!removeBuildTree(REPO_ROOT, name, true)) return ok(`build/${name} is already absent`);
  if (dry) return ok(`would remove build/${name}`);
  using _lock = await lockTree(name, 'bin/dev clean');
  if (onlyStale && !findStale(REPO_ROOT).some(({ path }) => path === `${REPO_ROOT}/build/${name}`))
    return ok(`kept build/${name}: it was used while this waited for it`);
  removeBuildTree(REPO_ROOT, name);
  ok(`removed build/${name}`);
}

async function stale() {
  const found = findStale(REPO_ROOT);
  let refused = 0;
  for (const { kind, path, days } of found) {
    const what = `${path.replace(`${REPO_ROOT}/`, '')} ${dim(`${kind}, unused for ${days} days`)}`;
    if (kind === 'log') {
      if (!dry) rmSync(path, { force: true });
      ok(`${dry ? 'would remove' : 'removed'} ${what}`);
      continue;
    }
    try {
      await removeTree(basename(path), true);
    } catch (error) {
      if (!(error instanceof CleanError)) throw error;
      warn(error.message); // The other trees are no less stale.
      refused += 1;
    }
  }
  if (refused > 0) process.exitCode = 1;
  if (found.length === 0) ok('nothing is stale. Where the space goes: bin/dev disk');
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

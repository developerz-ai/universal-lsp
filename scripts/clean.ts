#!/usr/bin/env bun
/**
 * bin/dev clean: delete build trees, or whatever has gone stale. It deletes only what
 * it can tell the build made (scripts/lib/clean.ts) and names what it leaves.
 */
import { existsSync, lstatSync, readlinkSync, rmSync, unlinkSync } from 'node:fs';
import { tmpdir } from 'node:os';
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
    `--stale deletes the build trees and gate logs unused for ${STALE_DAYS} days, and the\n` +
    'directories killed tests left in the temp directory a day ago or more.\n' +
    '--dry-run says what would go, and deletes nothing.',
  switches: ['--all', '--stale', '--dry-run'],
  args: [0, 1],
});
const dry = switches.has('--dry-run');
const modes = [args[0], ...['--all', '--stale'].filter((flag) => switches.has(flag))].filter(
  Boolean,
);
if (modes.length > 1) usageExit(`${modes.join(' and ')} together`, USAGE);
const typed = ['bin/dev', 'clean', ...process.argv.slice(2)].join(' ');

/** Delete one tree once nobody builds in it. */
async function removeTree(name: string) {
  // Refused or absent: say so now, not after waiting for the tree.
  if (!removeBuildTree(REPO_ROOT, name, true)) return ok(`build/${name} is already absent`);
  if (dry) return ok(`would remove build/${name}`);
  using _lock = await lockTree(name, typed);
  removeBuildTree(REPO_ROOT, name);
  ok(`removed build/${name}`);
}

async function stale() {
  const found = findStale(REPO_ROOT, tmpdir());
  for (const { kind, path, days } of found) {
    const what = `${path.replace(`${REPO_ROOT}/`, '')} ${dim(`${kind}, unused for ${days} days`)}`;
    if (dry) ok(`would remove ${what}`);
    else if (kind === 'tree') await removeTree(basename(path));
    else {
      rmSync(path, { recursive: true, force: true });
      ok(`removed ${what}`);
    }
  }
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

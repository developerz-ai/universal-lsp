#!/usr/bin/env bun
/**
 * bin/dev clean [preset | --all] — delete one preset's build tree (default dev),
 * or all of build/. The name is checked against CMakePresets.json first, so a
 * typo deletes nothing.
 */
import { lstatSync, rmdirSync } from 'node:fs';

import { list } from './lib/build-trees.ts';
import { CleanError, removeBuildTree } from './lib/clean.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';
import { presetNames } from './lib/presets.ts';
import { lockTree } from './lib/tree-lock.ts';

const argv = process.argv.slice(2);
if (argv.length > 1) {
  fail('usage: bin/dev clean [preset | --all]');
  process.exit(2);
}
const target = argv[0] ?? 'dev';

let rel = 'build';
if (target !== '--all') {
  const known = await presetNames();
  if (!known.includes(target)) {
    fail(`unknown preset "${target}" — CMakePresets.json has: ${known.join(', ')}, or pass --all`);
    process.exit(2);
  }
  rel = `build/${target}`;
}

try {
  // Not while somebody builds in it: each lock is held until this process ends.
  const build = `${REPO_ROOT}/build`;
  const all = target === '--all' && lstatSync(build, { throwIfNoEntry: false })?.isDirectory();
  const names = all ? list(build) : target === '--all' ? [] : [target];
  for (const name of names) await lockTree(name, 'bin/dev clean');
  if (all) {
    for (const name of names) removeBuildTree(REPO_ROOT, `build/${name}`);
    try {
      rmdirSync(build); // Only when empty: a tree configured since the listing stays.
    } catch (error) {
      // Gone: another `clean --all` was faster.
      if (!['ENOTEMPTY', 'ENOENT'].includes((error as NodeJS.ErrnoException).code ?? ''))
        throw error;
    }
    ok(`removed ${names.map((name) => `build/${name}`).join(', ') || 'build/, which was empty'}`);
  } else if (removeBuildTree(REPO_ROOT, rel)) {
    ok(`removed ${rel}/ — ccache still holds the objects, so the rebuild is mostly hits`);
  } else {
    ok(`${rel}/ is already absent`);
  }
} catch (err) {
  if (!(err instanceof CleanError)) throw err;
  fail(err.message);
  process.exit(1);
}

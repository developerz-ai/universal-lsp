#!/usr/bin/env bun
/**
 * bin/dev clean [preset | --all] — delete one preset's build tree (default dev),
 * or all of build/. The name is checked against CMakePresets.json first, so a
 * typo deletes nothing.
 */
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
  // Not while somebody builds in it: each lock is held until this process ends. A tree
  // first configured after this listing stays, and keeps build/ with it.
  const names = target === '--all' ? list(`${REPO_ROOT}/build`) : [target];
  for (const name of names) await lockTree(name, 'bin/dev clean');
  if (names.length > 0 && target === '--all') {
    for (const name of names) removeBuildTree(REPO_ROOT, `build/${name}`);
    ok(`removed ${names.map((name) => `build/${name}`).join(', ')}`);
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

#!/usr/bin/env bun
/**
 * bin/dev clean [preset | --all] — delete one preset's build tree (default dev),
 * or all of build/. The name is checked against CMakePresets.json first, so a
 * typo deletes nothing.
 */
import { existsSync, rmSync } from 'node:fs';

import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';
import { presetNames } from './lib/presets.ts';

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

if (!existsSync(`${REPO_ROOT}/${rel}`)) {
  ok(`${rel}/ is already absent`);
} else {
  rmSync(`${REPO_ROOT}/${rel}`, { recursive: true, force: true });
  ok(`removed ${rel}/ — ccache still holds the objects, so the rebuild is mostly hits`);
}

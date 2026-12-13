#!/usr/bin/env bun
/** bin/dev disk: where the space goes, and what frees it. It deletes nothing. */
import { tmpdir } from 'node:os';

import { cli } from './lib/cli.ts';
import {
  buildHoldings,
  cacheHoldings,
  freeSpace,
  gib,
  leftovers,
  pressure,
  table,
  total,
} from './lib/disk.ts';
import { REPO_ROOT } from './lib/git.ts';
import { ok, warn } from './lib/log.ts';

cli({
  usage: 'bin/dev disk',
  about:
    'One table: the build trees of every worktree, ccache, the dependency cache and leftover\n' +
    'ulsp directories in the temp directory, each with its size, its last use and the command\n' +
    'that frees it. Reads only; clones that are not worktrees of this repo are not listed.',
});

const trees = await buildHoldings(REPO_ROOT);
const rows = [...trees, ...(await cacheHoldings()), ...(await leftovers(tmpdir()))];
console.log(table(rows));
const free = freeSpace(REPO_ROOT);
console.log(`\n${gib(total(rows))} in all, ${gib(total(trees))} of it build trees`);
const problem = pressure(total(trees), free);
if (problem === null) ok(`${gib(free)} free on this disk`);
else warn(problem.replace(/\. What to free.*/, ''));

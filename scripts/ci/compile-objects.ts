#!/usr/bin/env bun
/**
 * Compile every object of a configured build tree and link nothing: what fills a compiler
 * cache, without the 240 test binaries (ci.yml `fill`).
 *
 *   bun run scripts/ci/compile-objects.ts <preset>
 */
import { isAbsolute, relative } from 'node:path';

import { cli } from '../lib/cli.ts';
import { attach } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail } from '../lib/log.ts';

/** The objects of a compile database, as ninja names them: relative to the build tree. */
export function objectsOf(commands: Array<{ output?: string }>, tree: string): string[] {
  const outputs = commands.flatMap(({ output }) => (output === undefined ? [] : [output]));
  return [...new Set(outputs.map((o) => (isAbsolute(o) ? relative(tree, o) : o)))].sort();
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run scripts/ci/compile-objects.ts <preset>',
    about: 'Compile every object of build/<preset>, linking nothing.',
    args: [1, 1],
  });
  const preset = args[0] as string;
  const tree = `${REPO_ROOT}/build/${preset}`;
  const database = Bun.file(`${tree}/compile_commands.json`);
  const objects = (await database.exists()) ? objectsOf(await database.json(), tree) : [];
  if (objects.length === 0) {
    fail(`build/${preset} names no object to compile. Fix: cmake --preset ${preset}`);
    process.exit(1);
  }
  console.log(`${objects.length} objects`);
  const build = ['cmake', '--build', '--preset', preset, '--target', ...objects];
  process.exit(await attach(build, REPO_ROOT));
}

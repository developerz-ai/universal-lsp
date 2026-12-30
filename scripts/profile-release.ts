#!/usr/bin/env bun
/**
 * bin/dev profile-release: the profile of the release binary, taken anew for every system.
 *
 * The checkout as it is now goes to a branch of its own, which starts .github/workflows/profile.yml:
 * a runner of each system builds the binary that counts, gives it a day's work and packs what it
 * counted. This waits, puts the files into cmake/profiles/ and deletes the branch. A system that made
 * none leaves its old one where it is, and this ends red. What goes is public for good, as with
 * `bin/dev remote` (scripts/lib/on-runner.ts). When to run it: docs/engine/releasing.md#the-profile.
 */
import { copyFileSync, existsSync, mkdirSync, statSync } from 'node:fs';
import { join } from 'node:path';

import { cli } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { onRunner } from './lib/on-runner.ts';
import { scratchDir } from './lib/scratch.ts';
import { profiledSystems } from './release/native-build.ts';

const DIR = 'cmake/profiles';

cli({
  usage: 'bin/dev profile-release',
  about:
    'Takes the profile that the compiler gets for the release binary anew, on a GitHub runner of each system,\n' +
    `from this checkout as it is now, and puts the files into ${DIR}/. Half an hour. PUBLIC FOR GOOD: your\n` +
    'commits and uncommitted changes. It names what goes before it pushes.',
});

const systems = await profiledSystems();
const { id, url } = await onRunner({
  prefix: 'profile',
  workflow: 'profile.yml',
  title: 'bin/dev profile-release',
  brings: 'the logs',
  over: `${systems.join(', ')}`,
});

using scratch = scratchDir('ulsp-profiles-');
// Each artifact in a directory of its name. One that is missing is told below, with its system.
const download = ['gh', 'run', 'download', String(id), '-p', 'profile-*', '-D', scratch.dir];
const got = await run(download, REPO_ROOT);
mkdirSync(join(REPO_ROOT, DIR), { recursive: true });
const missing: string[] = [];
for (const system of systems) {
  const file = `${system}.tar.zst`;
  const made = join(scratch.dir, `profile-${system}`, file);
  if (!existsSync(made)) {
    missing.push(system);
    continue;
  }
  copyFileSync(made, join(REPO_ROOT, DIR, file));
  step(`${DIR}/${file}: ${Math.round(statSync(made).size / 1024)} KiB`);
}
if (missing.length > 0) {
  fail(`no new profile for ${missing.join(', ')}: ${url}`);
  if (got.code !== 0) console.error(`   ${got.stderr.trim()}`);
  console.error(`   Why: gh run view ${id} --log-failed`);
  console.error(`   What it counted, and the binary: gh run download ${id} -p 'unfinished-*'`);
  process.exit(1);
}
ok(`all of them are new. Next: git add ${DIR}, and a rehearsal says how well they fit`);

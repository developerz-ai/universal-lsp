#!/usr/bin/env bun
/**
 * bin/dev profile-release: the profile of the release binary, taken anew for every system.
 *
 * The checkout as it is now goes to a branch of its own, which starts .github/workflows/profile.yml:
 * a runner of each system builds the binary that counts, gives it a day's work and packs what it
 * counted. This waits, puts the files into cmake/profiles/ and deletes the branch. A system that made
 * none leaves its old one where it is, and this ends red. So does a file that git does not have as it
 * is: nothing is written over that. What goes is public for good, as with
 * `bin/dev remote` (scripts/lib/on-runner.ts). When to run it: docs/engine/releasing.md#the-profile.
 */
import { existsSync, lstatSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import { cli } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { onRunner } from './lib/on-runner.ts';
import { replaceFile } from './lib/replace-file.ts';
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
const fileOf = (system: string) => `${DIR}/${system}.tar.zst`;

/**
 * The systems whose file is there with changes that are not in git: written over, they would be gone.
 * A link is there though what it names is not.
 */
async function unsaved(): Promise<string[]> {
  const files = systems.map(fileOf);
  const asked = ['git', 'ls-files', '-z', '--modified', '--others', '--', ...files];
  const { code, stdout, stderr } = await run(asked, REPO_ROOT);
  if (code !== 0) throw new Error(`${asked.join(' ')} exited ${code}: ${stderr.trim()}`);
  const changed = stdout.split('\0');
  const isThere = (file: string) =>
    lstatSync(join(REPO_ROOT, file), { throwIfNoEntry: false }) !== undefined;
  return systems.filter((system) => changed.includes(fileOf(system)) && isThere(fileOf(system)));
}

const mine = await unsaved();
if (mine.length > 0) {
  const files = mine.map(fileOf).join(' ');
  fail(`${files}: changed here and not in git, and a new profile would be written over it.`);
  console.error(`   Fix: git add ${files}, or git checkout -- it, and run this again`);
  process.exit(1);
}
const { id, repo, url, conclusion } = await onRunner({
  prefix: 'profile',
  workflow: 'profile.yml',
  title: 'bin/dev profile-release',
  brings: 'the logs',
  over: `${systems.join(', ')}`,
});

using scratch = scratchDir('ulsp-profiles-');
// Each artifact in a directory of its name. One that is missing is told below, with its system.
const download = [
  'gh',
  'run',
  'download',
  String(id),
  '--repo',
  repo,
  '-p',
  'profile-*',
  '-D',
  scratch.dir,
];
const got = await run(download, REPO_ROOT);
const missing: string[] = [];
const kept: string[] = [];
// Asked again: half an hour has gone by.
const changed = await unsaved();
for (const system of systems) {
  const made = join(scratch.dir, `profile-${system}`, `${system}.tar.zst`);
  if (!existsSync(made)) {
    missing.push(system);
    continue;
  }
  if (changed.includes(system)) {
    kept.push(system);
    continue;
  }
  const profile = readFileSync(made);
  replaceFile(join(REPO_ROOT, fileOf(system)), profile);
  step(`${fileOf(system)}: ${Math.round(profile.length / 1024)} KiB`);
}
for (const system of kept) {
  fail(`${fileOf(system)} was changed here while the runners worked, so it is as it was`);
  console.error(`   The new one: gh run download ${id} --repo ${repo} -n profile-${system}`);
}
if (missing.length > 0) {
  fail(`no new profile for ${missing.join(', ')}: ${url}`);
  if (got.code !== 0) console.error(`   ${got.stderr.trim()}`);
  console.error(`   Why: gh run view ${id} --repo ${repo} --log-failed`);
  console.error(
    `   What it counted, and the binary: gh run download ${id} --repo ${repo} -p 'unfinished-*'`,
  );
}
if (conclusion !== 'success') {
  fail(`the run ended with ${conclusion}, so what it made may not be what it should be: ${url}`);
  console.error(`   Why: gh run view ${id} --repo ${repo} --log-failed`);
}
if (missing.length + kept.length > 0 || conclusion !== 'success') process.exit(1);
ok(`all of them are new. Next: git add ${DIR}, and a rehearsal says how well they fit`);

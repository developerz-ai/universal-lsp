#!/usr/bin/env bun
/**
 * Hands compiled objects and clang-tidy verdicts from one push of a pull request to its next,
 * so the second push compiles what it changed and not all the pull request changed
 * (scripts/lib/donor-runs.ts names the runs that may give).
 *
 * Artifacts, not the cache service: a pull request's cache entries would push main's, which
 * every branch restores, out of the repository's quota. Compiled objects NEVER go to main's
 * caches this way: an earlier push may hold code no reviewer saw. Main compiles its own
 * (ci.yml `fill`).
 *
 *   handover.ts fetch <dir> <artifact>      lay the newest donor's files over <dir>
 *   handover.ts pack <dir> <out> [--keep]   what this job added to <dir>
 *
 * <artifact> is a name or a pattern (`objects-tidy-*`). `fetch` runs after the restore from
 * main's cache and first records what that held, so `pack` leaves main's files out. `pack` also
 * leaves out what nothing used since: ccache renews a file's time on every hit. --keep is for a
 * directory whose reader renews nothing (the clang-tidy verdicts). $DONOR_RUNS is a JSON list
 * of run ids, newest first.
 *
 * NEVER FATAL on the way in: without a donor the job compiles, which is slow and not wrong.
 */
import { existsSync, mkdirSync, readdirSync, statSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { cli, usageExit } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { scratchDir } from '../lib/scratch.ts';

const USAGE = 'bun run scripts/ci/handover.ts fetch <dir> <artifact> | pack <dir> <out> [--keep]';
const ARCHIVE = 'added.tar';

/** Path -> content hash of every file under `dir`, and when that was read. */
interface Before {
  at: number;
  files: Record<string, string>;
}

/** Every file under `dir` but ccache's bookkeeping: counters true of one directory only. */
function filesIn(dir: string): string[] {
  if (!existsSync(dir)) return [];
  return readdirSync(dir, { recursive: true, withFileTypes: true })
    .filter((entry) => entry.isFile())
    .map((entry) => join(entry.parentPath, entry.name).slice(dir.length + 1))
    .filter((file) => !/(?:^|\/)(?:stats|CACHEDIR\.TAG|lock|tmp)(?:\/|$)/.test(file))
    .sort();
}

const digest = async (path: string) => Bun.hash(await Bun.file(path).bytes()).toString(16);

const marks = () => join(process.env.RUNNER_TEMP ?? tmpdir(), 'handover-before.json');

async function fetch(dir: string, pattern: string): Promise<void> {
  const files: Record<string, string> = {};
  for (const file of filesIn(dir)) files[file] = await digest(join(dir, file));
  await lay(dir, pattern);
  // After the donor's files are there, so that only a use from now on counts.
  await Bun.write(marks(), JSON.stringify({ at: Date.now(), files } satisfies Before));
}

/** Unpack what the newest donor with any such artifact gives. */
async function lay(dir: string, pattern: string): Promise<void> {
  for (const donor of JSON.parse(process.env.DONOR_RUNS || '[]') as number[]) {
    using scratch = scratchDir('ulsp-handover-');
    const repo = process.env.GITHUB_REPOSITORY ?? '';
    // -p: each artifact in a directory of its own, whether one matches or six.
    const download = ['gh', 'run', 'download', String(donor), '-R', repo, '-p', pattern];
    const got = await run([...download, '-D', scratch.dir]);
    const artifacts = got.code === 0 ? readdirSync(scratch.dir) : [];
    for (const artifact of artifacts) {
      const archive = join(scratch.dir, artifact, ARCHIVE);
      const unpacked = await run(['tar', '--no-same-owner', '-xf', archive, '-C', dir]);
      console.log(
        unpacked.code === 0
          ? `${artifact}: from run ${donor}`
          : `::warning::${artifact} of run ${donor} does not unpack: ${unpacked.stderr}`,
      );
    }
    if (artifacts.length > 0) return;
  }
  console.log(`${pattern}: no donor has it`);
}

async function pack(dir: string, out: string, keep: boolean): Promise<void> {
  const before = (await Bun.file(marks()).json()) as Before;
  const added: string[] = [];
  for (const file of filesIn(dir)) {
    const path = join(dir, file);
    if (!keep && statSync(path).mtimeMs < before.at) continue;
    if (before.files[file] !== (await digest(path))) added.push(file);
  }
  mkdirSync(out, { recursive: true });
  using scratch = scratchDir('ulsp-handover-');
  const list = join(scratch.dir, 'files');
  await Bun.write(list, added.join('\n'));
  const packed = await run(['tar', '-cf', join(out, ARCHIVE), '-C', dir, '-T', list]);
  if (packed.code !== 0) throw new Error(`tar of ${added.length} files: ${packed.stderr}`);
  console.log(`${added.length} file(s) to hand over`);
}

if (import.meta.main) {
  const { args, switches } = cli({
    usage: USAGE,
    about: "Carry a job's results from one push of a pull request to the next.",
    switches: ['--keep'],
    args: [3, 3],
  });
  const [command, dir, what] = args as [string, string, string];
  mkdirSync(dir, { recursive: true });
  if (command === 'fetch') await fetch(dir, what);
  else if (command === 'pack') await pack(dir, what, switches.has('--keep'));
  else usageExit(`unknown command '${command}'`, USAGE);
}

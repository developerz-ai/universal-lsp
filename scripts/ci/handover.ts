#!/usr/bin/env bun
/**
 * Hands compiled objects and clang-tidy verdicts from one push of a pull request to its next,
 * so the second push compiles what it changed and not all the pull request changed
 * (scripts/lib/donor-runs.ts names the runs that may give).
 *
 * Artifacts, not the cache service: a pull request's cache entries would push main's, which
 * every branch restores, out of the repository's quota.
 *
 * THE TRUST BOUNDARY, held here: main's caches hold only work main's own runs did. `fetch`
 * refuses to run for any event but a pull request, so nothing a pull request made (an earlier
 * push may hold code no reviewer saw) can be laid in a directory main then saves; main
 * compiles and lints its own (ci.yml `fill`, `tidy`). Within one pull request a donor is a run of
 * a commit the head still holds (donor-runs.ts), and even so only cache entries are laid, known
 * by name (ENTRY): never a configuration, which could name a command for the compiler cache to
 * run, nor a link or a device. The jobs that take entries also read no configuration from the
 * cache directory (CCACHE_CONFIGPATH in ci.yml). An entry's content is the donor's word: who can
 * push to the branch can forge a result for the checks of this pull request, and of nothing else.
 *
 *   handover.ts fetch <dir> <artifact>                 lay the newest donor's files over <dir>
 *   handover.ts pack <dir> <out> [--keep] [--own]      what this job added to <dir>
 *
 * <artifact> is a name or a pattern (`objects-tidy-*`): of a file that several artifacts of the
 * donor hold, the newest is laid. `fetch` runs after the restore from
 * main's cache and first records what that held, so `pack` leaves main's files out. `pack` also
 * leaves out what nothing used since: ccache renews a file's time on every hit. --keep is for a
 * directory whose reader renews nothing (the clang-tidy verdicts). --own leaves out what the
 * donor laid and this job left as it was: of six clang-tidy shards, one carries the donor's
 * verdicts on and the others only their own. $DONOR_RUNS is a JSON list of run ids, newest
 * first.
 *
 * NEVER FATAL on the way in: without a donor the job compiles, which is slow and not wrong.
 */
import {
  copyFileSync,
  existsSync,
  mkdirSync,
  readdirSync,
  rmSync,
  statSync,
  utimesSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';

import { cli, usageExit } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { scratchDir } from '../lib/scratch.ts';

const USAGE =
  'bun run scripts/ci/handover.ts fetch <dir> <artifact> | pack <dir> <out> [--keep] [--own]';
/** Named to tar without its directory: GNU tar, which Git for Windows brings, reads `D:` as a host. */
const ARCHIVE = 'added.tar';

/** Path -> content hash of every file under `dir` before and after the donor's, and when. */
interface Before {
  at: number;
  files: Record<string, string>;
  laid: Record<string, string>;
}

export class HandoverError extends Error {}

/**
 * All that is handed on: a compiled result or a manifest as ccache names one, two to four
 * directories deep (4.9: a hash and `R` or `M`; 4.14: a hash alone), and a clang-tidy verdict
 * (tidy-cache.ts). Not what else ccache keeps there: its configuration, counters and locks.
 */
const ENTRY = /^(?:[0-9a-f]\/(?:[0-9a-f]\/){1,3}[0-9a-v]{20,}[RM]?|[0-9a-f]{32}\.json)$/;

/** Every entry under `dir`. */
function filesIn(dir: string): string[] {
  if (!existsSync(dir)) return [];
  return readdirSync(dir, { recursive: true, withFileTypes: true })
    .filter((entry) => entry.isFile())
    .map((entry) => join(entry.parentPath, entry.name).slice(dir.length + 1))
    .map((file) => file.replaceAll('\\', '/'))
    .filter((file) => ENTRY.test(file))
    .sort();
}

const digest = async (path: string) => Bun.hash(await Bun.file(path).bytes()).toString(16);

const marks = () => join(process.env.RUNNER_TEMP ?? tmpdir(), 'handover-before.json');

async function digests(dir: string): Promise<Record<string, string>> {
  const files: Record<string, string> = {};
  for (const file of filesIn(dir)) files[file] = await digest(join(dir, file));
  return files;
}

async function fetch(dir: string, pattern: string): Promise<void> {
  const event = process.env.GITHUB_EVENT_NAME;
  if (event !== 'pull_request')
    throw new HandoverError(
      `fetch ${pattern} in a '${event}' run: only a pull request's run takes a donor's files, ` +
        "or one could reach main's caches. Fix: give this step `if: github.event_name == 'pull_request'`.",
    );
  const files = await digests(dir);
  await lay(dir, pattern);
  // After the donor's files are there, so that only a use from now on counts.
  const laid = await digests(dir);
  await Bun.write(marks(), JSON.stringify({ at: Date.now(), files, laid } satisfies Before));
}

/**
 * Copies the cache entries under `from` into `to`; returns how many files were none.
 * `laid` holds the time of each file this donor gave already: the first clang-tidy shard hands
 * on what its own donor gave, so an old verdict and the new one of the shard that made it come
 * in two artifacts, in whatever order the directory lists them.
 */
function layEntries(from: string, to: string, laid: Map<string, number>): number {
  let refused = 0;
  for (const entry of readdirSync(from, { recursive: true, withFileTypes: true })) {
    if (entry.isDirectory()) continue;
    const source = join(entry.parentPath, entry.name);
    const file = source.slice(from.length + 1).replaceAll('\\', '/');
    if (!entry.isFile() || !ENTRY.test(file)) {
      refused++;
      continue;
    }
    const { atime, mtime } = statSync(source);
    if ((laid.get(file) ?? Number.NEGATIVE_INFINITY) >= mtime.getTime()) continue;
    laid.set(file, mtime.getTime());
    const target = join(to, file);
    mkdirSync(dirname(target), { recursive: true });
    rmSync(target, { force: true });
    copyFileSync(source, target);
    // The donor's times, not the copy's: a laid file is no use of this run's, and a
    // copy made in the millisecond fetch marks would otherwise count as one.
    utimesSync(target, atime, mtime);
  }
  return refused;
}

/** Unpack what the newest donor with any such artifact gives. */
async function lay(dir: string, pattern: string): Promise<void> {
  for (const donor of JSON.parse(process.env.DONOR_RUNS || '[]') as number[]) {
    using scratch = scratchDir('ulsp-handover-');
    const repo = process.env.GITHUB_REPOSITORY ?? '';
    // -p: each artifact in a directory of its own, whether one matches or six.
    const download = ['gh', 'run', 'download', String(donor), '-R', repo, '-p', pattern];
    const got = await run([...download, '-D', scratch.dir]);
    const artifacts = got.code === 0 ? readdirSync(scratch.dir).sort() : [];
    const laid = new Map<string, number>();
    for (const artifact of artifacts) {
      using staging = scratchDir('ulsp-handover-staging-');
      const unpack = ['tar', '--no-same-owner', '-xf', ARCHIVE, '-C', staging.dir];
      const unpacked = await run(unpack, join(scratch.dir, artifact));
      if (unpacked.code !== 0) {
        console.log(`::warning::${artifact} of run ${donor} does not unpack: ${unpacked.stderr}`);
        continue;
      }
      const refused = layEntries(staging.dir, dir, laid);
      console.log(`${artifact}: from run ${donor}`);
      if (refused > 0)
        console.log(
          `::warning::${artifact} of run ${donor}: ${refused} ${refused === 1 ? 'file that is' : 'files that are'} no cache entry left out`,
        );
    }
    if (artifacts.length > 0) return;
  }
  console.log(`${pattern}: no donor has it`);
}

async function pack(dir: string, out: string, keep: boolean, own: boolean): Promise<void> {
  const before = (await Bun.file(marks()).json()) as Before;
  const added: string[] = [];
  for (const file of filesIn(dir)) {
    const path = join(dir, file);
    if (!keep && statSync(path).mtimeMs < before.at) continue;
    const now = await digest(path);
    if (before.files[file] === now || (own && before.laid[file] === now)) continue;
    added.push(file);
  }
  mkdirSync(out, { recursive: true });
  using scratch = scratchDir('ulsp-handover-');
  const list = join(scratch.dir, 'files');
  await Bun.write(list, added.join('\n'));
  const packed = await run(['tar', '-cf', ARCHIVE, '-C', resolve(dir), '-T', list], out);
  if (packed.code !== 0) throw new Error(`tar of ${added.length} files: ${packed.stderr}`);
  console.log(`${added.length} file(s) to hand over`);
}

if (import.meta.main) {
  const { args, switches } = cli({
    usage: USAGE,
    about: "Carry a job's results from one push of a pull request to the next.",
    switches: ['--keep', '--own'],
    args: [3, 3],
  });
  const [command, dir, what] = args as [string, string, string];
  mkdirSync(dir, { recursive: true });
  if (command === 'fetch') await fetch(dir, what);
  else if (command === 'pack') await pack(dir, what, switches.has('--keep'), switches.has('--own'));
  else usageExit(`unknown command '${command}'`, USAGE);
}

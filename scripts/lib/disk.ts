/**
 * Where this repo's disk space goes: the build trees of every worktree, the caches they
 * share, and directories tests and tools left in the temp directory. It only reads; what
 * frees a row is a command for the person who knows whether it is still needed.
 */
import { existsSync, lstatSync, readdirSync, statfsSync } from 'node:fs';
import { homedir } from 'node:os';
import { basename, join } from 'node:path';

import { buildTrees, list, touched, treeUsed } from './build-trees.ts';
import { run, shellWord } from './cmd.ts';
import { presetNames } from './presets.ts';
import { listWorktrees } from './worktrees.ts';

export interface Holding {
  kind: 'build tree' | 'cache' | 'leftover';
  path: string;
  bytes: number;
  /** Milliseconds since the epoch; 0 when nothing says. */
  used: number;
  /** What to type to free it, or why not to yet. */
  free: string;
}

const DAY_MS = 24 * 60 * 60 * 1000;

export class DiskError extends Error {}

/** tests/engine/core/temp_dir.hpp: `ulsp_test_<test>_<random>`. */
const TEST_DIR = /^ulsp_test_\w+_\d+$/;
/** For what nothing proves this repo's: a name and an age are no reason to print `rm -rf`. */
const BY_HAND = 'look inside, then delete it yourself';

/** The newest change to a directory or an entry of it. */
const lastTouched = (path: string): number =>
  touched(path, ...list(path).map((entry) => `${path}/${entry}`));

/** Bytes on disk of each path, by `du`: what deleting it gives back, hard links counted once. */
export async function sizes(paths: string[]): Promise<number[]> {
  const out: number[] = [];
  for (const path of paths) {
    const res = await run(['du', '-sk', path]);
    const kib = Number(/^(\d+)\s/.exec(res.stdout)?.[1]);
    // A build or a test may delete a file under du, and the total still stands; or the
    // whole directory, which then holds nothing.
    if (Number.isInteger(kib)) out.push(kib * 1024);
    else if (!existsSync(path)) out.push(0);
    else throw new DiskError(`du -sk ${path}: ${res.stderr.trim()}`);
  }
  return out;
}

/** The trees CMake configured in every worktree of this repo, with their size. */
export async function buildHoldings(repoRoot: string): Promise<Holding[]> {
  const found: Array<Omit<Holding, 'bytes'>> = [];
  for (const { path: checkout } of await listWorktrees(repoRoot)) {
    const here = checkout === repoRoot ? '' : `cd ${shellWord(checkout)} && `;
    const { trees, leftovers } = buildTrees(checkout);
    for (const name of leftovers) {
      const path = `${checkout}/build/${name}`;
      const free = here ? BY_HAND : 'bin/dev clean --stale';
      found.push({ kind: 'build tree', path, used: treeUsed(path), free });
    }
    // `clean` here takes every tree. Another commit's may know only its own presets, if any.
    const presets =
      here && trees.length > 0 && existsSync(`${checkout}/CMakePresets.json`)
        ? await presetNames(checkout)
        : [];
    for (const name of trees) {
      const path = `${checkout}/build/${name}`;
      // `clean` would read a name like `--all` as an option.
      const known = (!here || presets.includes(name)) && !name.startsWith('-');
      const free = known ? `${here}bin/dev clean ${shellWord(name)}` : BY_HAND;
      found.push({ kind: 'build tree', path, used: treeUsed(path), free });
    }
  }
  const bytes = await sizes(found.map(({ path }) => path));
  return found.map((row, i) => ({ ...row, bytes: bytes[i] ?? 0 }));
}

/** The compiler cache and the dependency cache, where they exist. */
export async function cacheHoldings(env = process.env, home = homedir()): Promise<Holding[]> {
  const rows: Holding[] = [];
  if (Bun.which('ccache', { PATH: env.PATH ?? '' }) !== null) {
    const dir = (await run(['ccache', '--get-config', 'cache_dir'], undefined, env)).stdout.trim();
    const stats = (await run(['ccache', '--print-stats'], undefined, env)).stdout;
    const stat = (name: string) =>
      Number(new RegExp(`^${name}\\t(\\d+)$`, 'm').exec(stats)?.[1] ?? 0);
    if (dir !== '' && existsSync(dir))
      rows.push({
        kind: 'cache',
        path: dir,
        bytes: stat('cache_size_kibibyte') * 1024,
        used: stat('stats_updated_timestamp') * 1000,
        // Not --clear: every checkout on the machine would compile from nothing.
        free: 'ccache --evict-older-than 7d',
      });
  }
  const cpm = env.CPM_SOURCE_CACHE || join(home, '.cache/CPM');
  if (existsSync(cpm)) {
    const [bytes = 0] = await sizes([cpm]);
    // Maybe shared with other projects, and configured trees compile from it.
    const free = `${BY_HAND}; bin/dev deps fills it again`;
    rows.push({ kind: 'cache', path: cpm, bytes, used: lastTouched(cpm), free });
  }
  return rows;
}

/** `ulsp-*` and `ulsp_*` directories of this user in the temp directory. */
export async function leftovers(temp: string, now = Date.now()): Promise<Holding[]> {
  const mine = process.getuid?.();
  const paths = readdirSync(temp)
    .filter((name) => /^ulsp[-_]/.test(name))
    .map((name) => join(temp, name))
    .filter((path) => {
      const at = lstatSync(path, { throwIfNoEntry: false });
      return at?.isDirectory() === true && at.uid === mine;
    })
    .sort();
  const bytes = await sizes(paths);
  const rows: Holding[] = [];
  // Killed tests leave dozens: one row for each thing to do about them, not one for each.
  const group = (what: string, free: string, wanted: (path: string, used: number) => boolean) => {
    const members = paths
      .map((path, i) => ({ path, bytes: bytes[i] ?? 0, used: lastTouched(path) }))
      .filter(({ path, used }) => wanted(path, used));
    if (members.length === 0) return;
    rows.push({
      kind: 'leftover',
      path: `${temp}: ${members.length} ${what}`,
      bytes: total(members),
      used: Math.max(...members.map(({ used }) => used)),
      free,
    });
  };
  const recent = (used: number) => now - used < DAY_MS;
  const ofTest = (path: string) => TEST_DIR.test(basename(path));
  group('ulsp directories used today', 'tomorrow: a running test may own one', (_, used) =>
    recent(used),
  );
  group('directories of killed tests', BY_HAND, (path, used) => !recent(used) && ofTest(path));
  paths.forEach((path, i) => {
    const used = lastTouched(path);
    if (recent(used) || ofTest(path)) return;
    rows.push({ kind: 'leftover', path, bytes: bytes[i] ?? 0, used, free: BY_HAND });
  });
  return rows;
}

export const GIB = 1024 ** 3;
export const gib = (bytes: number) => `${(bytes / GIB).toFixed(1)} GiB`;
export const total = (rows: Array<{ bytes: number }>) =>
  rows.reduce((sum, { bytes }) => sum + bytes, 0);

/** Two checkouts after a full gate each (30 GiB measured); past it one is likely not in use. */
export const TREES_LIMIT = 60 * GIB;
/** Room for one more full gate: a full disk fails it in the middle of a link. */
export const FREE_FLOOR = 30 * GIB;

/** What `bin/dev doctor` warns about; null when there is room. */
export function pressure(trees: number, free: number): string | null {
  const problems = [
    ...(trees > TREES_LIMIT ? [`build trees hold ${gib(trees)}, over ${gib(TREES_LIMIT)}`] : []),
    ...(free < FREE_FLOOR ? [`only ${gib(free)} free on this disk, under ${gib(FREE_FLOOR)}`] : []),
  ];
  return problems.length === 0 ? null : `${problems.join('; ')}. What to free: bin/dev disk`;
}

/** Bytes an unprivileged process may still write on the disk holding `path`. */
export function freeSpace(path: string): number {
  const { bavail, bsize } = statfsSync(path);
  return bavail * bsize;
}

const ago = (used: number, now: number) => {
  if (used <= 0) return 'unknown';
  const hours = Math.floor((now - used) / (60 * 60 * 1000));
  return hours < 1 ? 'now' : hours < 48 ? `${hours} h ago` : `${Math.floor(hours / 24)} days ago`;
};

/** The table, largest first. */
export function table(rows: Holding[], now = Date.now(), home = homedir()): string {
  // Only where it is read: inside quotes a command's `~` would be another path.
  const short = (path: string) =>
    path.startsWith(`${home}/`) ? `~${path.slice(home.length)}` : path;
  const cells = [
    ['SIZE', 'LAST USE', 'WHAT', 'WHERE', 'TO FREE IT'],
    ...[...rows]
      .sort((a, b) => b.bytes - a.bytes)
      .map((row) => [gib(row.bytes), ago(row.used, now), row.kind, short(row.path), row.free]),
  ];
  const widths = [0, 1, 2, 3].map((i) => Math.max(...cells.map((line) => line[i]?.length ?? 0)));
  return cells
    .map(([size = '', ...rest]) =>
      [size.padStart(widths[0] ?? 0), ...rest.map((cell, i) => cell.padEnd(widths[i + 1] ?? 0))]
        .join('  ')
        .trimEnd(),
    )
    .join('\n');
}

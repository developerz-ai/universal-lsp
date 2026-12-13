/**
 * What `bin/dev clean` may delete: build trees of this checkout and its own gate logs.
 * Each is recognised by what its maker wrote, never by its place alone: a note
 * somebody saved under build/ or tmp/ is not ours, and one file nothing here can have
 * made keeps the whole tree.
 */
import {
  closeSync,
  lstatSync,
  openSync,
  readdirSync,
  readFileSync,
  readlinkSync,
  readSync,
  rmSync,
  type Stats,
} from 'node:fs';

export class CleanError extends Error {}

export const DAY_MS = 24 * 60 * 60 * 1000;
/** A tree or a log nobody touched for this long is stale. */
export const STALE_DAYS = 7;

const stat = (path: string): Stats | undefined => lstatSync(path, { throwIfNoEntry: false });
export const list = (dir: string): string[] =>
  stat(dir)?.isDirectory() ? readdirSync(dir).sort() : [];

/** CMake starts every cache with this line: the directory is a tree it configured. */
const CACHE_HEADER = '# This is the CMakeCache file.';
export function isBuildTree(path: string): boolean {
  const cache = `${path}/CMakeCache.txt`;
  if (!stat(path)?.isDirectory() || !stat(cache)?.isFile()) return false;
  const head = Buffer.alloc(CACHE_HEADER.length);
  const fd = openSync(cache, 'r');
  try {
    readSync(fd, head);
  } finally {
    closeSync(fd);
  }
  return head.toString() === CACHE_HEADER;
}

/** Directories CMake, CTest and CPM keep for themselves, at any depth. */
const TOOL_DIRS = new Set(['CMakeFiles', 'Testing', '_deps']);
/** What a configure or a test run of this project writes that no build.ninja rule names. */
const WRITTEN = [
  /^(?:CMakeCache\.txt|build\.ninja|\.ninja_(?:log|deps|lock)|compile_commands\.json)$/,
  /^(?:DartConfiguration\.tcl|cpm-package-lock\.cmake|vendor\/asio_src\.cpp)$/,
  /(?:^|\/)(?:cmake_install|CTestTestfile|\w+\[\d+\]_(?:include|tests)|\w+_test_labels)\.cmake$/,
  /^licenses\/[\w-]+\.txt$/,
  /^(?:(?:analysis|engine)\/)?generated\//,
  /^tidy-cache\/[a-f0-9]{32}\.json$/,
  /^tests\/engine\/mcp\/e2e\/(?:repo\/|xdg\/|stdin\.txt$)/,
  /^ulsp_relr_probe\.cpp$/,
  /(?:^|\/)\.mold-\w{6}$/, // Left by a linker that was killed.
];

/** Every file a rule of `build.ninja` makes, relative to the tree. */
function ninjaOutputs(tree: string): Set<string> {
  const file = `${tree}/build.ninja`;
  const made = new Set<string>();
  if (!stat(file)?.isFile()) return made; // The configure failed, or is not done.
  for (const line of readFileSync(file, 'utf8').split('\n')) {
    const [, outputs, rule] = /^build ((?:\$.|[^:$])+): (\S+)/.exec(line) ?? [];
    // `phony` names a thing without making it: a source, or an alias such as `all`.
    if (outputs === undefined || rule === 'phony') continue;
    for (const output of outputs.split(/(?<!\$) +/)) made.add(output.replace(/\$([ :$])/g, '$1'));
  }
  return made;
}

/** The files of a build tree that nothing here can have made, relative to it. An empty one holds nothing. */
export function strangers(tree: string): string[] {
  const made = ninjaOutputs(tree);
  const found: string[] = [];
  const walk = (dir: string) => {
    for (const entry of readdirSync(`${tree}/${dir}`, { withFileTypes: true })) {
      const path = `${dir}${entry.name}`;
      if (entry.isDirectory()) {
        if (!TOOL_DIRS.has(entry.name)) walk(`${path}/`);
      } else if (!made.has(path) && !WRITTEN.some((name) => name.test(path))) {
        const at = stat(`${tree}/${path}`);
        if (at !== undefined && !(at.isFile() && at.size === 0)) found.push(path);
      }
    }
  };
  walk('');
  return found.sort();
}

/** The first few of `files`, for a message. */
export const some = (files: string[]) =>
  `${files.slice(0, 5).join(', ')}${files.length > 5 ? ` and ${files.length - 5} more` : ''}`;

/** The entries of build/: the trees CMake configured, and the rest. */
export function buildTrees(repoRoot: string): { trees: string[]; others: string[] } {
  const names = list(`${repoRoot}/build`);
  const trees = names.filter((name) => isBuildTree(`${repoRoot}/build/${name}`));
  return { trees, others: names.filter((name) => !trees.includes(name)) };
}

/**
 * Remove `build/<name>` under `repoRoot`; `dry` only says whether it would. Returns
 * false when it was already absent.
 *
 * A symlinked `build` is refused: the recursive delete would run inside the link's
 * target, which is some other checkout's tree. A name that is a path is refused
 * here, at the delete: a preset called `../../x` is valid in CMakePresets.json and
 * would be a recursive delete outside this checkout.
 */
export function removeBuildTree(repoRoot: string, name: string, dry = false): boolean {
  if (name === '' || name === '.' || name === '..' || /[/\\]/.test(name)) {
    throw new CleanError(
      `"${name}" is not the name of a directory under build/: a preset name must be one ` +
        'directory name, with no path separator. Fix its name in CMakePresets.json.',
    );
  }
  const root = `${repoRoot}/build`;
  if (stat(root)?.isSymbolicLink()) {
    throw new CleanError(
      `build is a symlink to ${readlinkSync(root)}, so removing build/${name} would delete ` +
        'inside that directory. Remove the link (rm build), or clean from the checkout that owns it.',
    );
  }
  const path = `${root}/${name}`;
  if (stat(path) === undefined) return false;
  if (!isBuildTree(path)) {
    throw new CleanError(
      `build/${name} holds no CMakeCache.txt that CMake wrote, so it may not be a build tree. ` +
        `Look at it, and delete it yourself if nothing in it is needed: ${path}`,
    );
  }
  const unknown = strangers(path);
  if (unknown.length > 0) {
    throw new CleanError(
      `build/${name} holds files no build made: ${some(unknown)}. Move or delete them first. ` +
        '(A file the build does make belongs in WRITTEN, scripts/lib/clean.ts.)',
    );
  }
  if (!dry) rmSync(path, { recursive: true, force: true });
  return true;
}

export interface Stale {
  kind: 'tree' | 'log';
  path: string;
  days: number;
}

/** check-log.ts's names: `<ISO time, dashed>-<pid>.log`. */
const CHECK_LOG = /(?:^|\/)\d{4}-\d\d-\d\dT\d\d-\d\d-\d\d-\d{3}Z-\d+\.log$/;
/** A log bin/check wrote: its name, and the selection it begins with (scripts/check.ts). */
export function isGateLog(path: string): boolean {
  return (
    CHECK_LOG.test(path) &&
    stat(path)?.isFile() === true &&
    /^(?:$|full gate|files: |changed: )/.test(readFileSync(path, 'utf8'))
  );
}

export const touched = (...paths: string[]) =>
  Math.max(...paths.map((path) => stat(path)?.mtimeMs ?? 0));

/** When a build tree was last built or tested: ninja appends to its log on every build, ctest rewrites its own on every run. */
export const treeUsed = (path: string): number =>
  touched(
    ...['CMakeCache.txt', 'build.ninja', '.ninja_log', 'Testing/Temporary'].map(
      (sign) => `${path}/${sign}`,
    ),
  );

/** The build trees and gate logs unused for a week. */
export function findStale(repoRoot: string, now: number = Date.now()): Stale[] {
  const days = (used: number) => Math.floor((now - used) / DAY_MS);
  const found: Stale[] = [];
  if (!stat(`${repoRoot}/build`)?.isSymbolicLink()) {
    for (const name of buildTrees(repoRoot).trees) {
      const path = `${repoRoot}/build/${name}`;
      found.push({ kind: 'tree', path, days: days(treeUsed(path)) });
    }
  }
  const logs = `${repoRoot}/tmp/check`;
  for (const name of stat(`${repoRoot}/tmp`)?.isDirectory() ? list(logs) : []) {
    const path = `${logs}/${name}`;
    if (isGateLog(path)) found.push({ kind: 'log', path, days: days(touched(path)) });
  }
  return found.filter(({ days }) => days >= STALE_DAYS);
}

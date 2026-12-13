/**
 * What `bin/dev clean` deletes: the files a build is known to make, in the build trees
 * of this checkout, and its own gate logs. Anything else stays where it is, and the
 * caller names it: a note somebody saved under build/ or tmp/ is not ours.
 */
import { readdirSync, readFileSync, readlinkSync, rmdirSync, rmSync, unlinkSync } from 'node:fs';

import { isBuildTree, list, stat } from './build-trees.ts';

export class CleanError extends Error {}

export const DAY_MS = 24 * 60 * 60 * 1000;
/** A tree or a log nobody touched for this long is stale. */
export const STALE_DAYS = 7;

/**
 * Deleted whole, and the caller says so: CPM's directory at the root of the tree, and
 * CMake's beside each file CMake writes. Nothing records what they unpack and compile.
 */
export const WHOLE = ['CMakeFiles', '_deps'];
/** What a configure or a test run of this project writes: ninja's log has the rest. */
const WRITTEN = [
  /^(?:CMakeCache\.txt|build\.ninja|\.ninja_(?:log|deps|lock)|compile_commands\.json)$/,
  /^(?:DartConfiguration\.tcl|cpm-package-lock\.cmake|vendor\/asio_src\.cpp|ulsp_relr_probe\.cpp)$/,
  /(?:^|\/)(?:cmake_install|CTestTestfile|\w+\[\d+\]_(?:include|tests)|\w+_test_labels)\.cmake$/,
  /^Testing\/Temporary\/(?:CTest(?:CostData|Checkpoint)\.txt|LastTest\w*\.log)(?:\.tmp)?$/,
  /^licenses\/[\w-]+\.txt$/,
  /^generated\/(?:scanner_prototypes\/[\w-]+\.h|astro_scanner\/(?:tag\.h|scanner\.c))$/,
  /^analysis\/generated\/grammars\.spec$/,
  /^engine\/generated\/(?:daemon\/service_templates\.inc(?:\.new)?|(?:release_key|official_plugins)\.inc)$/,
  /^tidy-cache\/[a-f0-9]{32}\.json$/,
  /^tests\/engine\/mcp\/e2e\/(?:stdin\.txt|repo\/(?:README\.md|go\/main\.go|pkg\/(?:__init__|service|store)\.py|src\/(?:config|log|main)\.ts|test\/config\.test\.ts|tests\/test_service\.py))$/,
  /^tests\/engine\/mcp\/e2e\/xdg\/ulsp\/(?:\.sweep|[a-f0-9]{16}\/(?:last-used|ulsp\.log|(?:writer\.)?lock|index\.ulix|pack-\d+\.ulp|facts-\d+\.ulf))$/,
  /(?:^|\/)\.mold-\w{6}$/, // Left by a linker that was killed.
];

/**
 * When ninja last made each file, in milliseconds, those of targets that are gone since
 * included. A newer file took the place of an output: somebody else's. Ninja 1.12 logs
 * the start of the command and not the file's time, hence its duration.
 */
function ninjaOutputs(tree: string): Map<string, number> {
  const made = new Map<string, number>();
  if (!stat(`${tree}/.ninja_log`)?.isFile()) return made; // Nothing was built yet.
  for (const line of readFileSync(`${tree}/.ninja_log`, 'utf8').split('\n')) {
    const [start, end, mtime, output] = line.split('\t');
    if (output) made.set(output, Number(mtime) / 1e6 + Number(end) - Number(start));
  }
  return made;
}
/** A library's links are made just after it, in the same command. */
const SLACK_MS = 5_000;

/** Two cleanups at once may both get here: one that is gone already is as good. */
export function removeIfEmpty(dir: string) {
  try {
    rmdirSync(dir);
  } catch (error) {
    if (!['ENOTEMPTY', 'ENOENT'].includes((error as NodeJS.ErrnoException).code ?? '')) throw error;
  }
}

/**
 * Delete from a build tree what a build made, and each directory once it is empty;
 * `dry` deletes nothing. Returns what stays, relative to the tree.
 */
export function sweep(tree: string, dry = false): string[] {
  const made = ninjaOutputs(tree);
  // Last: without them an interrupted sweep would not know the tree again.
  const last = ['.ninja_log', 'CMakeCache.txt'];
  const walk = (dir: string): string[] => {
    const entries = readdirSync(`${tree}/${dir}`, { withFileTypes: true });
    entries.sort((a, b) => last.indexOf(a.name) - last.indexOf(b.name));
    const cmake = entries.some(({ name }) => ['cmake_install.cmake', last[1]].includes(name));
    const left = entries.flatMap((entry) => {
      const path = `${dir}${entry.name}`;
      const whole =
        entry.isDirectory() && (path === '_deps' || (cmake && entry.name === 'CMakeFiles'));
      if (entry.isDirectory() && !whole) return walk(`${path}/`);
      const ours =
        whole ||
        WRITTEN.some((name) => name.test(path)) ||
        (stat(`${tree}/${path}`)?.mtimeMs ?? 0) <=
          (made.get(path) ?? Number.NEGATIVE_INFINITY) + SLACK_MS;
      if (!ours) return [path];
      if (!dry)
        whole ? rmSync(`${tree}/${path}`, { recursive: true }) : unlinkSync(`${tree}/${path}`);
      return [];
    });
    if (dry || left.length > 0) return left;
    try {
      rmdirSync(`${tree}/${dir}`);
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code !== 'ENOTEMPTY') throw error;
      return readdirSync(`${tree}/${dir}`).map((name) => `${dir}${name}`); // Saved meanwhile.
    }
    return [];
  };
  return walk('').sort();
}

/** The first few of `files`, for a message. */
export const some = (files: string[]) =>
  `${files.slice(0, 5).join(', ')}${files.length > 5 ? ` and ${files.length - 5} more` : ''}`;

/**
 * The path of `build/<name>`, which need not exist. A symlinked `build` is refused: the
 * delete would run inside the link's target, some other checkout's tree. So is a name
 * that is a path: a preset called `../../x` is valid in CMakePresets.json.
 */
export function treePath(repoRoot: string, name: string): string {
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
  return `${root}/${name}`;
}

/** Sweep `build/<name>`; what stays in it, or null when there is no such tree. */
export function removeBuildTree(repoRoot: string, name: string, dry = false): string[] | null {
  const path = treePath(repoRoot, name);
  if (stat(path) === undefined) return null;
  if (!isBuildTree(path)) {
    throw new CleanError(
      `build/${name} holds no CMakeCache.txt that CMake wrote, so it may not be a build tree. ` +
        `Look at it, and delete it yourself if nothing in it is needed: ${path}`,
    );
  }
  return sweep(path, dry);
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

/** Whole days since `used`. */
export const daysSince = (used: number) => Math.floor((Date.now() - used) / DAY_MS);

/** Everything in tmp/check, whoever wrote it. */
export const checkLogs = (repoRoot: string): string[] =>
  stat(`${repoRoot}/tmp`)?.isDirectory()
    ? list(`${repoRoot}/tmp/check`).map((name) => `${repoRoot}/tmp/check/${name}`)
    : [];

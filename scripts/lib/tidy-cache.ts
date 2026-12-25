/**
 * A content-addressed cache of clean clang-tidy results, so a file whose inputs
 * did not change is not linted again. One entry per linted file, under
 * TIDY_CACHE_DIR; CI restores it from the last push to main, then from the
 * pull request's own last run (scripts/ci/handover.ts).
 *
 * An entry is a HIT only when every input clang-tidy read is byte-identical:
 *
 *   config   the clang-tidy binary (`--version`), every `.clang-tidy` and
 *            `.clang-format` in the tree, CACHE_FORMAT. A run with extra
 *            arguments (a `--config-file`, a plugin…) does not use the cache.
 *   flags    every compile_commands.json entry it has. The database is tidy-db.ts's,
 *            which gives each linted file one. A file with none keys on the WHOLE
 *            database: clang-tidy borrows the flags of a file it picks there.
 *   deps     the file itself and every header the frontend opened, system and
 *            third-party ones included, by sha256 of their contents. The list
 *            is clang's own `-H` include trace, recorded on the miss that
 *            linted the file: no include scan, nothing guessed.
 *   shadows  every path in the tree that shares a basename with one of those
 *            headers. A header that starts to exist where an include search
 *            would now find it first must share the name it shadows, so a new
 *            `src/a.hpp` misses every entry that opened some `a.hpp`.
 *   links    (in config) every symlink in the tree and its target: retargeting
 *            one, an include directory say, changes what a search finds while
 *            no header's bytes or name change.
 *
 * Only a clean run (exit 0) is stored, with its output, which a hit replays: a
 * warning that is not an error still shows on every run. A failure is never
 * cached, so a red file is linted every time until it is fixed.
 *
 * THE TREE MOVING DURING A RUN. Every verdict — stored or replayed — is for
 * the bytes on disk when it was made, and a digest taken earlier in the run
 * (they are memoised) may describe older ones. So nothing is trusted that
 * changed after the run began (fileChangedAt): a store is skipped, and
 * `staleHits` names every replayed file one of whose inputs moved, for the
 * driver to lint again.
 *
 * What the key cannot see: a `__has_include` of a file that does not exist
 * (no linted source uses one), and a change outside the tree to what an
 * include search finds (a new runner image changes the binary first).
 */
import { lstat, mkdir, readlink, rename, rm } from 'node:fs/promises';
import { basename, isAbsolute, resolve, sep } from 'node:path';

import { buildRules } from './cmake-rules.ts';
import { argvOf, type CompileCommand } from './compile-commands.ts';
import { fileChangedAt } from './file-changed.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { TIDY_BUILD_DIR } from './tidy-scope.ts';

/** Where the entries live: beside the compile database they were keyed on. */
export const TIDY_CACHE_DIR = `${TIDY_BUILD_DIR}/tidy-cache`;

/** Where `tidy.ts --shard` exports that shard's entries, for CI to merge. */
export const TIDY_SHARD_EXPORT_DIR = `${TIDY_BUILD_DIR}/tidy-cache-shard`;

/** Bump when the entry shape or the meaning of a key changes: every entry misses. */
const CACHE_FORMAT = 'tidy-cache/3';

/**
 * Paths in the working tree's file listing that would decide what the cache
 * holds: an entry (a verdict nobody ran), or a file — a symlink — at the cache
 * directory or any directory above it, which points the cache wherever the
 * commit likes. The restored cache is ignored by git (`/build/`), so it never
 * shows up here: only a commit can put a path in this list.
 */
export const entriesInTree = (tree: string[]) =>
  tree.filter(
    (path) =>
      path === TIDY_CACHE_DIR ||
      path.startsWith(`${TIDY_CACHE_DIR}/`) ||
      TIDY_CACHE_DIR.startsWith(`${path}/`),
  );

/**
 * Appended to every linted file's clang-tidy arguments: the driver's `-H`
 * prints each header the frontend opens, one per line, to stderr. It changes
 * no diagnostic. (`-MD` cannot be used: clang-tidy strips every `-M` flag.)
 */
export const INCLUDE_TRACE_ARGS = ['--extra-arg=-H'];

/** One `-H` line: a run of dots (the include depth), a space, the path. */
const TRACE_LINE = /^\.+ (.+)$/;

/** Split clang's include trace out of clang-tidy's stderr: the headers, and the rest verbatim. */
export function splitIncludeTrace(stderr: string): { headers: string[]; rest: string } {
  const headers = new Set<string>();
  const rest: string[] = [];
  for (const line of stderr.split('\n')) {
    const match = TRACE_LINE.exec(line);
    if (match) headers.add(match[1] as string);
    else rest.push(line);
  }
  return { headers: [...headers], rest: rest.join('\n') };
}

export const sha256 = (data: string | Uint8Array) =>
  new Bun.CryptoHasher('sha256').update(data).digest('hex');

/** A file's content hash, memoised for one run; undefined when it does not exist. */
export type HashFile = (path: string) => Promise<string | undefined>;

export function fileHasher(): HashFile {
  const memo = new Map<string, Promise<string | undefined>>();
  return (path) => {
    let hash = memo.get(path);
    if (hash === undefined) {
      const file = Bun.file(path);
      hash = file
        .exists()
        .then(async (exists) => (exists ? sha256(await file.bytes()) : undefined));
      memo.set(path, hash);
    }
    return hash;
  };
}

export class TidyCacheError extends Error {
  constructor(problem: string) {
    super(
      `${problem}. Fix: delete ${TIDY_CACHE_DIR}/ (it only costs a full lint), or regenerate ` +
        `the compile database: cmake --preset dev`,
    );
    this.name = 'TidyCacheError';
  }
}

/**
 * The `flags` key of every file, from the parsed compile_commands.json. A file
 * keys on its own entry; one that has none on the whole database, which is what
 * clang-tidy interpolates its flags from.
 */
export function compileFlags(database: unknown, source: string): (absPath: string) => string {
  if (!Array.isArray(database) || database.length === 0) {
    throw new TidyCacheError(`${source}: expected a non-empty array of compile commands`);
  }
  // A file built twice (two targets) has two entries, and clang-tidy runs with
  // one of them: every one is an input, in database order.
  const commands = new Map<string, unknown[]>();
  for (const entry of database as CompileCommand[]) {
    if (typeof entry?.directory !== 'string' || typeof entry.file !== 'string') {
      throw new TidyCacheError(`${source}: an entry has no 'directory' or 'file'`);
    }
    const file = isAbsolute(entry.file) ? entry.file : resolve(entry.directory, entry.file);
    const command = [entry.directory, entry.command ?? entry.arguments];
    commands.set(file, [...(commands.get(file) ?? []), command]);
  }
  const own = new Map([...commands].map(([file, list]) => [file, sha256(JSON.stringify(list))]));
  const whole = sha256(JSON.stringify([...own].sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))));
  return (absPath) => own.get(absPath) ?? whole;
}

/**
 * The directory clang-tidy compiles a file in, which relative `-H` paths are
 * relative to: a translation unit's entry's, when all its entries agree.
 * Undefined for a header (clang-tidy picks a stand-in entry) or a file whose
 * entries disagree: a relative trace path then names no one file.
 */
export function compileDirectory(database: unknown): (absPath: string) => string | undefined {
  const dirs = new Map<string, Set<string>>();
  for (const entry of database as CompileCommand[]) {
    const file = isAbsolute(entry.file) ? entry.file : resolve(entry.directory, entry.file);
    dirs.set(file, (dirs.get(file) ?? new Set()).add(entry.directory));
  }
  return (absPath) => {
    const found = dirs.get(absPath);
    return found?.size === 1 ? [...found][0] : undefined;
  };
}

/** The directories a database's commands search for headers. */
export function includeDirs(database: readonly CompileCommand[]): string[] {
  const dirs = new Set<string>();
  for (const entry of database) {
    const argv = argvOf(entry);
    argv.forEach((arg, i) => {
      const flag = /^-(?:isystem|iquote|idirafter|I)/.exec(arg)?.[0];
      if (flag === undefined) return;
      const dir = arg.length > flag.length ? arg.slice(flag.length) : argv[i + 1];
      if (dir !== undefined) dirs.add(resolve(entry.directory, dir));
    });
  }
  return [...dirs];
}

/**
 * The `links` key: every symlink among the tree's paths and where it points.
 * `lstat` of a listed path, so a link inside a linked directory is not
 * followed twice; a path gone since the listing is skipped.
 */
export async function treeLinks(root: string, tree: string[]): Promise<string> {
  const links: Array<[string, string]> = [];
  for (const path of tree) {
    const node = await lstat(`${root}${sep}${path}`).catch((error: NodeJS.ErrnoException) => {
      if (error.code === 'ENOENT') return undefined;
      throw error;
    });
    if (node?.isSymbolicLink()) links.push([path, await readlink(`${root}${sep}${path}`)]);
  }
  return sha256(JSON.stringify(links.sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))));
}

/** The `config` key: everything every clang-tidy process reads, whatever it lints. */
export function cacheConfig(
  tidyVersion: string,
  configFiles: Record<string, string>,
  links: string,
) {
  const files = Object.entries(configFiles).sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0));
  return sha256(JSON.stringify([CACHE_FORMAT, tidyVersion, files, links]));
}

/** A clean result, replayed on a hit. */
export interface TidyOutput {
  stdout: string;
  stderr: string;
}

/**
 * The files that decide every entry's flags and checks: the build's own, not a test's, and the
 * two configurations. Read by the plan, which runs before anything is configured.
 */
export const RULE_FILES =
  /^(?!tests\/)(?:.*\/)?CMakeLists\.txt$|^CMakePresets\.json$|^cmake\/|^third_party\/manifest\.json$|(?:^|\/)\.clang-(?:tidy|format)$/;

/**
 * Digest of what RULE_FILES say, `files` being path -> text: how the code is built and checked,
 * with the lists of what is built left out (buildRules), so that adding a source changes none,
 * and the version, so that a release changes none.
 * And of the `machine`, a runner's image: its packages decide which clang-tidy and which C++
 * library there are, and the plan runs where no clang-tidy is installed to ask.
 */
export function treeRules(files: Record<string, string>, machine: string): string {
  const unversioned = (text: string) =>
    text.replace(/^.*x-release-please-.*$/gm, (line) => line.replace(/\b\d+(?:\.\d+)*\b/g, ''));
  const rules = Object.entries(files)
    .map(([path, text]) => [
      path,
      path.endsWith('CMakeLists.txt') ? buildRules(unversioned(text)) : text,
    ])
    .sort(([a = ''], [b = '']) => (a < b ? -1 : a > b ? 1 : 0));
  return sha256(JSON.stringify([CACHE_FORMAT, PINNED_CLANG_TIDY, machine, rules]));
}

interface Entry extends TidyOutput {
  file: string;
  config: string;
  flags: string;
  /** treeRules of the last run it held in: for the plan alone (likelyStale), never for a lookup. */
  rules: string;
  /** Absolute path -> sha256, the file itself included. */
  deps: Record<string, string>;
  /** Digest of every tree path sharing a basename with a dep. */
  shadows: string;
}

export interface TidyCacheOptions {
  /** Absolute directory holding the entries. */
  dir: string;
  /** Absolute repo root: linted files are repo-relative. */
  root: string;
  config: string;
  rules: string;
  flags: (absPath: string) => string;
  hash: HashFile;
  /** The working tree's files, repo-relative: where a shadowing header would appear. */
  tree: string[];
  /** When the run began (ms since the epoch): an input modified since is not stored. */
  since: number;
  /** Absolute paths every lint reads (configs, the compile database): checked like deps. */
  inputs: string[];
  /** Where each file compiles (compileDirectory): relative trace paths resolve there. */
  directory: (absPath: string) => string | undefined;
  /** When a path last changed (fileChangedAt); injected by tests, whose writes share a clock tick. */
  changedAt?: (path: string) => Promise<number | undefined>;
}

/**
 * The files whose verdict `dir` cannot replay as far as the tree alone can tell: no entry, one
 * made under other `rules` (treeRules), or an input in it that differs now. An ESTIMATE, made
 * before anything is configured (the flags and the binary are not known yet), and used only to
 * plan how many jobs share the work: what each file gets is decided by `TidyCache.lookup`. An
 * input that is not on this machine, or not generated yet, says nothing.
 */
export async function likelyStale(
  dir: string,
  root: string,
  files: readonly string[],
  hash: HashFile,
  rules: string,
): Promise<string[]> {
  const inTree = (path: string) =>
    path.startsWith(`${root}${sep}`) && !path.startsWith(`${root}${sep}build${sep}`);
  const stale: string[] = [];
  for (const file of files) {
    const stored = Bun.file(entryFile(dir, file));
    const entry = (await stored.exists()) ? ((await stored.json()) as Partial<Entry>) : {};
    const { deps } = entry;
    let same = entry.rules === rules && typeof deps === 'object' && deps !== null;
    for (const [dep, digest] of Object.entries(deps ?? {})) {
      const now = await hash(dep);
      if (now === undefined ? inTree(dep) : now !== digest) same = false;
      if (!same) break;
    }
    if (!same) stale.push(file);
  }
  return stale;
}

const entryFile = (dir: string, file: string) => `${dir}/${sha256(file).slice(0, 32)}.json`;

export class TidyCache {
  private byName: Map<string, string[]> | undefined;
  /** Every file replayed this run, with the paths its verdict depends on. */
  private readonly hits = new Map<string, string[]>();
  /** The paths staleHits found changed, for the driver to name. */
  readonly moved: string[] = [];

  constructor(private readonly options: TidyCacheOptions) {}

  /** Changed at or after the run began, or no longer resolving. */
  private async unstable(path: string): Promise<boolean> {
    const at = await (this.options.changedAt ?? fileChangedAt)(path);
    return at === undefined || at >= this.options.since;
  }

  /** The `shadows` key of a set of deps: every tree path named like one of them. */
  private shadows(deps: string[]): string {
    if (this.byName === undefined) {
      this.byName = new Map();
      for (const path of this.options.tree) {
        const name = basename(path);
        this.byName.set(name, [...(this.byName.get(name) ?? []), path]);
      }
    }
    const names = new Set(deps.map((dep) => basename(dep)));
    const paths = [...names].flatMap((name) => this.byName?.get(name) ?? []).sort();
    return sha256(JSON.stringify(paths));
  }

  private entryPath(file: string) {
    return entryFile(this.options.dir, file);
  }

  /** The stored clean result when every input is unchanged; undefined on any difference. */
  async lookup(file: string): Promise<TidyOutput | undefined> {
    const { root, config, rules, flags, hash } = this.options;
    const path = this.entryPath(file);
    const stored = Bun.file(path);
    if (!(await stored.exists())) return undefined;
    let entry: Entry;
    try {
      entry = (await stored.json()) as Entry;
    } catch (error) {
      throw new TidyCacheError(`${path} (the entry for ${file}) is not JSON: ${error}`);
    }
    if (entry.file !== file || typeof entry.deps !== 'object' || entry.deps === null) {
      throw new TidyCacheError(`${path} does not hold an entry for ${file}`);
    }
    if (entry.config !== config || entry.flags !== flags(resolve(root, file))) return undefined;
    if (entry.shadows !== this.shadows(Object.keys(entry.deps))) return undefined;
    for (const [dep, digest] of Object.entries(entry.deps)) {
      if ((await hash(dep)) !== digest) return undefined;
    }
    this.hits.set(file, Object.keys(entry.deps));
    // It holds under these rules too: else every later plan counts it as work.
    if (entry.rules !== rules) await this.write({ ...entry, rules });
    return { stdout: entry.stdout, stderr: entry.stderr };
  }

  private async write(entry: Entry): Promise<void> {
    await mkdir(this.options.dir, { recursive: true });
    const path = this.entryPath(entry.file);
    const temp = `${path}.${process.pid}.tmp`;
    await Bun.write(temp, JSON.stringify(entry));
    await rename(temp, path);
  }

  /**
   * The files replayed this run whose verdict may describe bytes no longer on
   * disk: an input of theirs, or a run-wide one, changed after the run began.
   * Their digests may have been taken (and memoised) before the change. The
   * driver lints them again, uncached. Call once every lookup is done.
   * `treeMoved`: the tree's file list or its links changed during the run, so
   * an include search may now find another header: every hit is stale.
   */
  async staleHits(treeMoved: boolean): Promise<string[]> {
    if (this.hits.size === 0) return [];
    if (treeMoved) return [...this.hits.keys()];
    for (const input of this.options.inputs) {
      if (!(await this.unstable(input))) continue;
      this.moved.push(input);
      return [...this.hits.keys()];
    }
    const moved = new Map<string, boolean>();
    const stale: string[] = [];
    for (const [file, deps] of this.hits) {
      for (const dep of deps) {
        if (!moved.has(dep)) {
          moved.set(dep, await this.unstable(dep));
          if (moved.get(dep)) this.moved.push(dep);
        }
        if (moved.get(dep)) {
          stale.push(file);
          break;
        }
      }
    }
    return stale;
  }

  /**
   * Record a CLEAN run of `file`, which opened `headers` (as clang printed them:
   * absolute, or relative to the directory the file compiles in). Written whole
   * and renamed into place: a killed run leaves no half entry. False when it
   * was not stored: an input changed under the run, or a relative path names no
   * one file.
   */
  async store(file: string, headers: string[], output: TidyOutput): Promise<boolean> {
    const { root, config, rules, flags, hash, inputs, directory } = this.options;
    const self = resolve(root, file);
    const cwd = directory(self);
    const paths: string[] = [self];
    for (const header of headers) {
      if (isAbsolute(header)) paths.push(header);
      else if (cwd === undefined) return false;
      // Joined as text: `..` in a trace path climbs from where links led.
      else paths.push(`${cwd}${sep}${header}`);
    }
    const deps: Record<string, string> = {};
    for (const dep of paths) {
      const digest = await hash(dep);
      // Checked AFTER hashing: an edit before this check shows in its times, and
      // an edit after it came after both clang-tidy's read and the digest.
      if (digest === undefined || (await this.unstable(dep))) return false;
      deps[dep] = digest;
    }
    for (const input of inputs) {
      if (await this.unstable(input)) return false;
    }
    await this.write({
      file,
      config,
      flags: flags(self),
      rules,
      deps,
      shadows: this.shadows(Object.keys(deps)),
      ...output,
    });
    return true;
  }

  /**
   * Copy the entries of `files` into `out`, emptied first: what one CI shard
   * hands on to be merged and saved. The cache itself is left whole.
   */
  async exportTo(files: string[], out: string): Promise<number> {
    await rm(out, { recursive: true, force: true });
    await mkdir(out, { recursive: true });
    let copied = 0;
    for (const file of files) {
      const entry = Bun.file(this.entryPath(file));
      if (!(await entry.exists())) continue;
      await Bun.write(`${out}/${basename(this.entryPath(file))}`, entry);
      copied += 1;
    }
    return copied;
  }
}

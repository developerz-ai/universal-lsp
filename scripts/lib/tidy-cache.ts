/**
 * A content-addressed cache of clean clang-tidy results, so a file whose inputs
 * did not change is not linted again. One entry per linted file, under
 * TIDY_CACHE_DIR; CI restores it from the last push to main.
 *
 * An entry is a HIT only when every input clang-tidy read is byte-identical:
 *
 *   config   the clang-tidy binary (`--version`), every `.clang-tidy` and
 *            `.clang-format` in the tree, CACHE_FORMAT. A run with extra
 *            arguments (a `--config-file`, a plugin…) does not use the cache.
 *   flags    a translation unit: every compile_commands.json entry it has. A header
 *            is not in the database — clang-tidy borrows the flags of a file it
 *            picks from the WHOLE database — so a header keys on all of it.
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
import { basename, dirname, isAbsolute, parse, resolve, sep } from 'node:path';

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

interface CompileCommand {
  directory: string;
  file: string;
  command?: string;
  arguments?: string[];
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
 * The `flags` key of every file, from the parsed compile_commands.json. A
 * translation unit keys on its own entry; any other file on the whole database,
 * which is what clang-tidy interpolates a header's flags from.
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

interface Entry extends TidyOutput {
  file: string;
  config: string;
  flags: string;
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

interface LinkTimes {
  mtimeMs: number;
  ctimeMs: number;
  isSymbolicLink(): boolean;
}

/** The two calls fileChangedAt makes; tests pass times they choose. */
export interface LinkFs {
  lstat(path: string): Promise<LinkTimes>;
  readlink(path: string): Promise<string>;
}

/** Symlinks one resolution may follow, as the kernel's ELOOP limit. */
const MAX_LINKS = 40;

/**
 * When what `path` names last changed, in ms since the epoch; undefined when
 * it does not resolve (gone, dangling, a link loop). The path is resolved by
 * hand, one component at a time, and the latest mtime/ctime of EVERY node the
 * resolution touches counts: each directory (one moved into place has a new
 * ctime), each symlink, including links reached through other links (a link
 * retargeted anywhere in a chain has a new ctime while its targets keep old
 * ones), and the file (a replacement that kept an old mtime, `cp -p`, cannot
 * keep an old ctime). A directory's times also move when a file is added in
 * it: such a run is not cached, the safe direction.
 */
export async function fileChangedAt(
  path: string,
  fs: LinkFs = { lstat, readlink },
): Promise<number | undefined> {
  let latest = 0;
  let links = 0;
  // The tree moving under the walk (a link gone, or no longer a link, between
  // two calls) means unresolved: not stored, never an error in a clean lint.
  const moved = (error: NodeJS.ErrnoException) => {
    if (['ENOENT', 'ENOTDIR', 'EINVAL'].includes(error.code ?? '')) return undefined;
    throw error;
  };
  const walk = async (absolute: string): Promise<string | undefined> => {
    // From the native root (`/`, `C:\`).
    const { root } = parse(absolute);
    let at = root;
    // A backslash is a name character on POSIX, a separator only on Windows.
    for (const part of absolute.slice(root.length).split(sep === '/' ? '/' : /[\\/]/)) {
      if (part === '' || part === '.') continue;
      if (part === '..') {
        at = dirname(at);
        continue;
      }
      const next = at.endsWith(sep) ? `${at}${part}` : `${at}${sep}${part}`;
      const node = await fs.lstat(next).catch(moved);
      if (node === undefined) return undefined;
      latest = Math.max(latest, node.mtimeMs, node.ctimeMs);
      if (!node.isSymbolicLink()) {
        at = next;
        continue;
      }
      links += 1;
      if (links > MAX_LINKS) return undefined;
      const target = await fs.readlink(next).catch(moved);
      if (target === undefined) return undefined;
      // Joined as text: path.join would fold `x/..` before `x` is resolved.
      const resolved = await walk(isAbsolute(target) ? target : `${at}${sep}${target}`);
      if (resolved === undefined) return undefined;
      at = resolved;
    }
    return at;
  };
  const absolute = isAbsolute(path) ? path : `${process.cwd()}${sep}${path}`;
  return (await walk(absolute)) === undefined ? undefined : latest;
}

export class TidyCache {
  private byName: Map<string, string[]> | undefined;
  /** Every file replayed this run, with the paths its verdict depends on. */
  private readonly hits = new Map<string, string[]>();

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
    return `${this.options.dir}/${sha256(file).slice(0, 32)}.json`;
  }

  /** The stored clean result when every input is unchanged; undefined on any difference. */
  async lookup(file: string): Promise<TidyOutput | undefined> {
    const { root, config, flags, hash } = this.options;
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
    return { stdout: entry.stdout, stderr: entry.stderr };
  }

  /**
   * The files replayed this run whose verdict may describe bytes no longer on
   * disk: an input of theirs, or a run-wide one, changed after the run began.
   * Their digests may have been taken (and memoised) before the change. The
   * driver lints them again, uncached. Call once every lookup is done.
   */
  async staleHits(): Promise<string[]> {
    if (this.hits.size === 0) return [];
    for (const input of this.options.inputs) {
      if (await this.unstable(input)) return [...this.hits.keys()];
    }
    const moved = new Map<string, boolean>();
    const stale: string[] = [];
    for (const [file, deps] of this.hits) {
      for (const dep of deps) {
        if (!moved.has(dep)) moved.set(dep, await this.unstable(dep));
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
    const { dir, root, config, flags, hash, inputs, directory } = this.options;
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
    const entry: Entry = {
      file,
      config,
      flags: flags(self),
      deps,
      shadows: this.shadows(Object.keys(deps)),
      ...output,
    };
    await mkdir(dir, { recursive: true });
    const path = this.entryPath(file);
    const temp = `${path}.${process.pid}.tmp`;
    await Bun.write(temp, JSON.stringify(entry));
    await rename(temp, path);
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

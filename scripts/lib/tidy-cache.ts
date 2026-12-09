/**
 * A content-addressed cache of clean clang-tidy results, so a file whose inputs
 * did not change is not linted again. One entry per linted file, under
 * TIDY_CACHE_DIR; CI restores it from the last push to main.
 *
 * An entry is a HIT only when every input clang-tidy read is byte-identical:
 *
 *   config   the clang-tidy binary (`--version`), every `.clang-tidy` and
 *            `.clang-format` in the tree, the extra arguments, CACHE_FORMAT
 *   flags    a translation unit: its own compile_commands.json entry. A header
 *            is not in the database — clang-tidy borrows the flags of a file it
 *            picks from the WHOLE database — so a header keys on all of it.
 *   deps     the file itself and every header the frontend opened, system and
 *            third-party ones included, by sha256 of their contents. The list
 *            is clang's own `-H` include trace, recorded on the miss that
 *            linted the file: no include scan, nothing guessed.
 *
 * Only a clean run (exit 0) is stored, with its output, which a hit replays: a
 * warning that is not an error still shows on every run. A failure is never
 * cached, so a red file is linted every time until it is fixed.
 *
 * What the key cannot see: a header that starts to exist where it did not, and
 * would now win an include search or flip a `__has_include`. The project's own
 * includes are namespaced (`engine/…`, `analysis/…`) and no linted source uses
 * `__has_include`; a new header elsewhere changes the compile database first.
 */
import { existsSync } from 'node:fs';
import { mkdir, readdir, rename, rm } from 'node:fs/promises';
import { isAbsolute, resolve } from 'node:path';

import { TIDY_BUILD_DIR } from './tidy-scope.ts';

/** Where the entries live: beside the compile database they were keyed on. */
export const TIDY_CACHE_DIR = `${TIDY_BUILD_DIR}/tidy-cache`;

/** Bump when the entry shape or the meaning of a key changes: every entry misses. */
const CACHE_FORMAT = 'tidy-cache/1';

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
  const own = new Map<string, string>();
  for (const entry of database as CompileCommand[]) {
    if (typeof entry?.directory !== 'string' || typeof entry.file !== 'string') {
      throw new TidyCacheError(`${source}: an entry has no 'directory' or 'file'`);
    }
    const file = isAbsolute(entry.file) ? entry.file : resolve(entry.directory, entry.file);
    own.set(file, sha256(JSON.stringify([entry.directory, entry.command ?? entry.arguments])));
  }
  const whole = sha256(JSON.stringify([...own].sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))));
  return (absPath) => own.get(absPath) ?? whole;
}

/** The `config` key: everything every clang-tidy process reads, whatever it lints. */
export function cacheConfig(
  tidyVersion: string,
  configFiles: Record<string, string>,
  extra: string[],
) {
  const files = Object.entries(configFiles).sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0));
  return sha256(JSON.stringify([CACHE_FORMAT, tidyVersion, files, extra]));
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
}

export interface TidyCacheOptions {
  /** Absolute directory holding the entries. */
  dir: string;
  /** Absolute repo root: linted files are repo-relative. */
  root: string;
  config: string;
  flags: (absPath: string) => string;
  hash: HashFile;
}

export class TidyCache {
  constructor(private readonly options: TidyCacheOptions) {}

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
    for (const [dep, digest] of Object.entries(entry.deps)) {
      if ((await hash(dep)) !== digest) return undefined;
    }
    return { stdout: entry.stdout, stderr: entry.stderr };
  }

  /**
   * Record a CLEAN run of `file`, which opened `headers` (absolute or relative to
   * the root, as clang printed them). Written whole and renamed into place: a
   * killed run leaves no half entry.
   */
  async store(file: string, headers: string[], output: TidyOutput): Promise<void> {
    const { dir, root, config, flags, hash } = this.options;
    const self = resolve(root, file);
    const deps: Record<string, string> = {};
    for (const dep of [self, ...headers.map((h) => resolve(root, h))]) {
      const digest = await hash(dep);
      // clang just read it: a missing header means the tree changed under the run.
      if (digest === undefined) return;
      deps[dep] = digest;
    }
    const entry: Entry = { file, config, flags: flags(self), deps, ...output };
    await mkdir(dir, { recursive: true });
    const path = this.entryPath(file);
    const temp = `${path}.${process.pid}.tmp`;
    await Bun.write(temp, JSON.stringify(entry));
    await rename(temp, path);
  }

  /** Drop every entry but the ones for `files`: what one CI shard hands on to be saved. */
  async keepOnly(files: string[]): Promise<void> {
    const { dir } = this.options;
    const keep = new Set(files.map((file) => this.entryPath(file).slice(dir.length + 1)));
    if (!existsSync(dir)) return;
    const present = await readdir(dir);
    await Promise.all(
      present
        .filter((name) => !keep.has(name))
        .map((name) => rm(`${dir}/${name}`, { force: true })),
    );
  }
}

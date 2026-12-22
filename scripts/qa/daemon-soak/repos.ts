/**
 * The soak's repositories: private clones of real checkouts, what an agent asks about
 * in each, the files it writes, and the branch it switches to. Every write and every
 * `git checkout` goes to a clone under the run's scratch directory — `inScratch` refuses
 * anything else, so a target repository is only ever read (`git clone --local`).
 */
import {
  closeSync,
  constants,
  ftruncateSync,
  lstatSync,
  mkdirSync,
  openSync,
  readSync,
  writeFileSync,
} from 'node:fs';
import { dirname, join, relative, resolve, sep } from 'node:path';

import { run } from '../../lib/cmd.ts';
import { fnv1a, QaError } from '../lib/stats.ts';
import { classify, type RepoClass } from './plan.ts';

export interface SoakRepo extends RepoClass {
  index: number;
  label: string;
  /** The clone, under the scratch directory. */
  root: string;
  /** Definitions sampled from its sources: what an agent asks about. */
  names: string[];
  /** The commit the clone starts on, and the commit it switches to; null: no history. */
  home: string;
  away: string | null;
}

const DEFINITION =
  /\b(?:def|function|class|module|fn|struct|func|defmodule|interface|type|enum|trait|impl)\s+([A-Za-z_][A-Za-z0-9_]{3,})/g;

/** Pure: the names a source text defines, in order, without repeats. */
export function definedNames(text: string): string[] {
  return [...new Set([...text.matchAll(DEFINITION)].map((m) => m[1] as string))];
}

/**
 * Up to `count` paths that `keep` takes, picked by hash so two runs sample the same files.
 * `keep` may read the disk: it is asked in that order, and no more once there are enough.
 */
export function samplePaths(
  paths: string[],
  count: number,
  keep: (path: string) => boolean = () => true,
): string[] {
  const kept: string[] = [];
  for (const path of [...paths].sort((a, b) => fnv1a(a) - fnv1a(b) || a.localeCompare(b))) {
    if (kept.length >= count) break;
    if (keep(path)) kept.push(path);
  }
  return kept;
}

const MARKER: Record<string, { ext: string; text: (name: string) => string }> = {
  typescript: { ext: 'ts', text: (n) => `export function ${n}(): number {\n  return 1;\n}\n` },
  javascript: { ext: 'js', text: (n) => `export function ${n}() {\n  return 1;\n}\n` },
  ruby: { ext: 'rb', text: (n) => `def ${n}\n  1\nend\n` },
  python: { ext: 'py', text: (n) => `def ${n}():\n    return 1\n` },
  rust: { ext: 'rs', text: (n) => `pub fn ${n}() -> i32 {\n    1\n}\n` },
  go: { ext: 'go', text: (n) => `package soak\n\nfunc ${n}() int {\n\treturn 1\n}\n` },
  cpp: { ext: 'cpp', text: (n) => `int ${n}() {\n    return 1;\n}\n` },
  c: { ext: 'c', text: (n) => `int ${n}(void) {\n    return 1;\n}\n` },
  elixir: { ext: 'ex', text: (n) => `defmodule SoakMarker do\n  def ${n}, do: 1\nend\n` },
};

/**
 * Pure: the file an agent writes — a definition of `name` in the repository's own
 * language (TypeScript where the soak has no template), at a path only the soak uses.
 */
export function markerFile(language: string, agent: number, slot: number, name: string) {
  const m = MARKER[language] ?? (MARKER.typescript as (typeof MARKER)[string]);
  return { path: `__soak__/a${agent}/w${slot}.${m.ext}`, text: m.text(name) };
}

/** Pure: does an answer list `name` defined in `path`, the file the soak wrote it to? */
export const foundMarker = (answer: string, name: string, path: string) =>
  new RegExp(`\\b${name} ${path.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}:\\d`).test(answer);

/** Refuses a path outside the run's scratch directory: no write ever reaches a target. */
export function inScratch(scratch: string, path: string): string {
  const full = resolve(path);
  if (!full.startsWith(resolve(scratch) + sep))
    throw new QaError(`refusing to write ${full}: outside the soak's scratch dir ${scratch}`);
  return full;
}

/** `name` in the directory open as `dir`: openat(2), which node:fs lacks, by Linux's /proc. */
const entry = (dir: number, name: string) => `/proc/self/fd/${dir}/${name}`;

/**
 * Writes `rel` under `root`, inside `scratch` — every write the soak makes goes through
 * here. A clone checks out whatever its repository tracks, symlinks included, and a
 * checkout may run right now, so the lexical check is not enough: each component below
 * `scratch` is made and opened in the directory opened before it, never through a symlink.
 */
export function writeIn(
  scratch: string,
  root: string,
  rel: string,
  data: string | Uint8Array,
  mode = 0o644,
): void {
  const full = inScratch(scratch, join(root, rel));
  const parts = relative(resolve(scratch), full).split(sep);
  const name = parts.pop() as string;
  const open = (path: string, flags: number, what: string) => {
    try {
      return openSync(path, flags | constants.O_NOFOLLOW, mode);
    } catch (error) {
      if (!['ELOOP', 'ENOTDIR'].includes((error as NodeJS.ErrnoException).code ?? '')) throw error;
      throw new QaError(`refusing to write ${full}: ${what} is a symlink or not a directory`);
    }
  };
  let dir = openSync(resolve(scratch), constants.O_RDONLY | constants.O_DIRECTORY);
  try {
    for (const part of parts) {
      try {
        mkdirSync(entry(dir, part));
      } catch (error) {
        if ((error as NodeJS.ErrnoException).code !== 'EEXIST') throw error;
      }
      const next = open(entry(dir, part), constants.O_RDONLY | constants.O_DIRECTORY, part);
      closeSync(dir);
      dir = next;
    }
    const file = open(entry(dir, name), constants.O_WRONLY | constants.O_CREAT, name);
    try {
      ftruncateSync(file, 0);
      writeFileSync(file, data);
    } finally {
      closeSync(file);
    }
  } finally {
    closeSync(dir);
  }
}

/** Bytes read from each sampled file: a generated giant costs no more than a page of source. */
const SAMPLE_BYTES = 256 << 10;

/** Up to `budget` names defined in the first SAMPLE_BYTES of each of `paths`, in order. */
export function sampledNames(root: string, paths: string[], budget: number): string[] {
  const names = new Set<string>();
  const buf = Buffer.alloc(SAMPLE_BYTES);
  for (const p of paths) {
    const fd = openSync(join(root, p), 'r');
    let n: number;
    try {
      n = readSync(fd, buf, 0, SAMPLE_BYTES, 0);
    } finally {
      closeSync(fd);
    }
    for (const name of definedNames(buf.toString('utf8', 0, n))) {
      if (names.size >= budget) return [...names];
      names.add(name);
    }
  }
  return [...names];
}

/** Git's output verbatim: a NUL-delimited listing keeps every byte of every path. */
async function gitRaw(args: string[], cwd: string): Promise<string> {
  const r = await run(['git', ...args], cwd);
  if (r.code !== 0)
    throw new QaError(`git ${args.join(' ')} in ${cwd}: ${r.stderr.trim() || `exit ${r.code}`}`);
  return r.stdout;
}

const git = async (args: string[], cwd: string) => (await gitRaw(args, cwd)).trim();

/**
 * Pure: where a switch goes — the most recently committed other branch, else the commit
 * 20 first-parent steps back (the oldest one in a shorter history); null when HEAD is
 * the only commit. `firstParents` is HEAD's first-parent history, HEAD first.
 */
export function awayRef(
  head: string,
  branches: Array<{ ref: string; sha: string }>,
  firstParents: string[],
): string | null {
  const other = branches.find((b) => b.sha !== head);
  if (other) return other.ref;
  return firstParents.length > 1
    ? (firstParents[Math.min(20, firstParents.length - 1)] ?? null)
    : null;
}

/** A private clone of `source` under `scratch`, classified and sampled. */
export async function cloneRepo(source: string, scratch: string, index: number): Promise<SoakRepo> {
  const root = inScratch(scratch, join(scratch, 'repos', `r${index}`));
  mkdirSync(dirname(root), { recursive: true });
  await git(['clone', '--quiet', '--local', '--no-hardlinks', resolve(source), root], scratch);
  const paths = (await gitRaw(['ls-files', '-z'], root)).split('\0').filter(Boolean);
  const cls = classify(paths);
  // Regular files only: a tracked symlink may dangle, a submodule is a directory.
  const regular = (p: string) =>
    lstatSync(join(root, p), { throwIfNoEntry: false })?.isFile() ?? false;
  const sources = paths.filter((p) => classify([p]).language === cls.language);
  const names = sampledNames(root, samplePaths(sources, 60, regular), 60);
  const head = await git(['rev-parse', 'HEAD'], root);
  const listed = await git(
    [
      'for-each-ref',
      '--sort=-committerdate',
      '--format=%(refname:short) %(objectname)',
      'refs/remotes',
    ],
    root,
  );
  const branches = listed
    .split('\n')
    .filter((l) => l && !l.startsWith('origin/HEAD') && !/^origin /.test(l))
    .map((l) => {
      const [ref = '', sha = ''] = l.split(' ');
      return { ref, sha };
    });
  const firstParents = (
    await git(['rev-list', '--first-parent', '--max-count=21', 'HEAD'], root)
  ).split('\n');
  const away = awayRef(head, branches, firstParents);
  return {
    ...cls,
    index,
    label: '',
    root,
    names,
    home: head,
    away: away && (await git(['rev-parse', away], root)),
  };
}

/** Checks the clone out at the other end of its switch; returns where it is now. */
export async function switchBranch(scratch: string, repo: SoakRepo, toAway: boolean) {
  const root = inScratch(scratch, repo.root);
  if (repo.away === null) throw new QaError(`${repo.label}: no commit to switch to`);
  // Only the soak's own __soak__ files are untracked here; a checkout keeps them.
  await git(['checkout', '--quiet', '--detach', toAway ? repo.away : repo.home], root);
  const changed = await git(['diff', '--name-only', repo.home, repo.away], root);
  return { changedFiles: changed.split('\n').filter(Boolean).length };
}

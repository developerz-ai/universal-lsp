/**
 * The soak's repositories: private clones of real checkouts, what an agent asks about
 * in each, the files it writes, and the branch it switches to. Every write and every
 * `git checkout` goes to a clone under the run's scratch directory — `inScratch` refuses
 * anything else, so a target repository is only ever read (`git clone --local`).
 */
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve, sep } from 'node:path';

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
  /** The branch the clone starts on, and the commit it switches to; null: no history. */
  home: string;
  away: string | null;
}

const DEFINITION =
  /\b(?:def|function|class|module|fn|struct|func|defmodule|interface|type|enum|trait|impl)\s+([A-Za-z_][A-Za-z0-9_]{3,})/g;

/** Pure: the names a source text defines, in order, without repeats. */
export function definedNames(text: string): string[] {
  return [...new Set([...text.matchAll(DEFINITION)].map((m) => m[1] as string))];
}

/** Pure: up to `count` paths, picked by hash so two runs sample the same files. */
export function samplePaths(paths: string[], count: number): string[] {
  return [...paths].sort((a, b) => fnv1a(a) - fnv1a(b) || a.localeCompare(b)).slice(0, count);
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

export function writeIn(scratch: string, root: string, rel: string, text: string): void {
  const path = inScratch(scratch, join(root, rel));
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, text);
}

async function git(args: string[], cwd: string): Promise<string> {
  const r = await run(['git', ...args], cwd);
  if (r.code !== 0)
    throw new QaError(`git ${args.join(' ')} in ${cwd}: ${r.stderr.trim() || `exit ${r.code}`}`);
  return r.stdout.trim();
}

/**
 * Pure: where a switch goes — the most recently committed other branch, else a commit
 * 20 back (fewer in a short history); null when HEAD is the only commit.
 */
export function awayRef(
  head: string,
  branches: Array<{ ref: string; sha: string }>,
  commits: number,
): string | null {
  const other = branches.find((b) => b.sha !== head);
  if (other) return other.ref;
  return commits > 1 ? `HEAD~${Math.min(20, commits - 1)}` : null;
}

/** A private clone of `source` under `scratch`, classified and sampled. */
export async function cloneRepo(source: string, scratch: string, index: number): Promise<SoakRepo> {
  const root = inScratch(scratch, join(scratch, 'repos', `r${index}`));
  mkdirSync(dirname(root), { recursive: true });
  await git(['clone', '--quiet', '--local', '--no-hardlinks', resolve(source), root], scratch);
  const paths = (await git(['ls-files'], root)).split('\n').filter(Boolean);
  const cls = classify(paths);
  const sources = paths.filter((p) => classify([p]).language === cls.language);
  const names = new Set<string>();
  for (const p of samplePaths(sources, 60)) {
    for (const n of definedNames(readFileSync(join(root, p), 'utf8'))) names.add(n);
    if (names.size >= 60) break;
  }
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
  const commits = Number(await git(['rev-list', '--count', 'HEAD'], root));
  const away = awayRef(head, branches, commits);
  return {
    ...cls,
    index,
    label: '',
    root,
    names: [...names],
    home: await git(['rev-parse', '--abbrev-ref', 'HEAD'], root),
    away: away && (await git(['rev-parse', away], root)),
  };
}

/** Checks the clone out at the other end of its switch; returns where it is now. */
export async function switchBranch(scratch: string, repo: SoakRepo, toAway: boolean) {
  const root = inScratch(scratch, repo.root);
  if (repo.away === null) throw new QaError(`${repo.label}: no commit to switch to`);
  // Only the soak's own __soak__ files are untracked here; a checkout keeps them.
  await git(
    toAway ? ['checkout', '--quiet', '--detach', repo.away] : ['checkout', '--quiet', repo.home],
    root,
  );
  const changed = await git(['diff', '--name-only', repo.home, repo.away], root);
  return { changedFiles: changed.split('\n').filter(Boolean).length };
}

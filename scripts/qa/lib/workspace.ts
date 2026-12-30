/**
 * Copy-on-read. QA never runs the engine (or codegraph) inside a target repository:
 * the tracked files are copied into a scratch dir first, so an edit storm, a marker
 * file or a `.codegraph/` directory can only ever land in the copy.
 */
import { copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { dirname, extname, join } from 'node:path';

import { run } from '../../lib/cmd.ts';
import { trackAll } from './checkout.ts';
import { QaError } from './stats.ts';

/** Directories a non-git walk never descends into: build output and dependency caches. */
const SKIP_DIRS = new Set([
  '.git',
  'node_modules',
  'build',
  'dist',
  'target',
  '.venv',
  'venv',
  '__pycache__',
  '.next',
  '.cache',
  '.codegraph',
  '.ulsp',
]);

export const shouldSkipDir = (name: string) => SKIP_DIRS.has(name);

/** Extension → language label for the harness's own census (not the engine's). */
const LANGUAGES: Record<string, string> = {
  '.c': 'c',
  '.h': 'c',
  '.cc': 'cpp',
  '.cpp': 'cpp',
  '.cxx': 'cpp',
  '.hpp': 'cpp',
  '.hh': 'cpp',
  '.go': 'go',
  '.java': 'java',
  '.js': 'javascript',
  '.mjs': 'javascript',
  '.cjs': 'javascript',
  '.jsx': 'javascript',
  '.ts': 'typescript',
  '.mts': 'typescript',
  '.cts': 'typescript',
  '.tsx': 'tsx',
  '.py': 'python',
  '.rb': 'ruby',
  '.rs': 'rust',
  '.lua': 'lua',
  '.sh': 'bash',
  '.bash': 'bash',
  '.kt': 'kotlin',
  '.kts': 'kotlin',
  '.swift': 'swift',
  '.ex': 'elixir',
  '.exs': 'elixir',
  '.gd': 'gdscript',
  '.php': 'php',
  '.cs': 'csharp',
  '.scala': 'scala',
};

export function languageOf(path: string): string | null {
  // `.d.ts` is TypeScript too; extname already yields `.ts`.
  return LANGUAGES[extname(path).toLowerCase()] ?? null;
}

/**
 * Files to copy: git's view when the tree is a checkout, a filtered walk otherwise. git lists a
 * deleted file until that is staged, and a submodule or a link to a directory: those are left out.
 */
export async function listFiles(root: string): Promise<string[]> {
  if (existsSync(join(root, '.git'))) {
    const res = await run(['git', '-C', root, 'ls-files', '-z', '-co', '--exclude-standard']);
    if (res.code !== 0) throw new QaError(`git ls-files in ${root} failed: ${res.stderr.trim()}`);
    const listed = res.stdout.split('\0').filter(Boolean);
    return listed.filter((rel) => {
      const path = join(root, rel);
      return existsSync(path) && statSync(path).isFile(); // stat throws where `a` of `a/b` is a file
    });
  }
  const out: string[] = [];
  const walk = (rel: string) => {
    for (const ent of readdirSync(join(root, rel), { withFileTypes: true })) {
      const child = rel ? `${rel}/${ent.name}` : ent.name;
      if (ent.isDirectory()) {
        if (!shouldSkipDir(ent.name)) walk(child);
      } else if (ent.isFile()) {
        out.push(child);
      }
    }
  };
  walk('');
  return out.sort();
}

/** Copies `files` (relative to `src`) into `dest`; a vanished file is skipped, not fatal. */
export function copyFiles(src: string, files: string[], dest: string): number {
  let copied = 0;
  for (const rel of files) {
    const from = join(src, rel);
    let st: ReturnType<typeof statSync>;
    try {
      st = statSync(from);
    } catch {
      continue; // deleted in the working tree but still listed by git
    }
    if (!st.isFile()) continue;
    mkdirSync(dirname(join(dest, rel)), { recursive: true });
    copyFileSync(from, join(dest, rel));
    copied++;
  }
  return copied;
}

export interface LanguageCensus {
  files: number;
  loc: number;
  bytes: number;
}

/** Per-language file and line counts of a tree: the denominator for budgets and rates. */
export function census(root: string, files: string[]): Record<string, LanguageCensus> {
  const out: Record<string, LanguageCensus> = {};
  for (const rel of files) {
    const lang = languageOf(rel);
    if (!lang) continue;
    let text: string;
    try {
      text = readFileSync(join(root, rel), 'utf8');
    } catch {
      continue;
    }
    const entry = out[lang] ?? { files: 0, loc: 0, bytes: 0 };
    entry.files++;
    entry.loc += countLines(text);
    entry.bytes += Buffer.byteLength(text);
    out[lang] = entry;
  }
  return out;
}

export function countLines(text: string): number {
  if (text.length === 0) return 0;
  let n = 0;
  for (let i = 0; i < text.length; i++) if (text.charCodeAt(i) === 10) n++;
  return text.endsWith('\n') ? n : n + 1;
}

/**
 * Copy a repo (or one subdirectory of it) into `dest`, a checkout if it was one. Returns the root
 * to index and its files, relative to that root.
 */
export async function snapshotTree(
  src: string,
  dest: string,
  subdir?: string,
): Promise<{ root: string; files: string[] }> {
  const prefix = subdir ? `${subdir}/` : '';
  const files = (await listFiles(src)).filter((f) => f.startsWith(prefix));
  if (files.length === 0) throw new QaError(`nothing to copy from ${src}/${prefix}`);
  copyFiles(src, files, dest);
  if (existsSync(join(src, '.git'))) await trackAll(dest);
  return { root: join(dest, prefix), files: files.map((f) => f.slice(prefix.length)) };
}

/** Digest the paths and actual bytes in a private, completed snapshot. */
export async function snapshotIdentity(root: string, files: readonly string[]): Promise<string> {
  const hash = new Bun.CryptoHasher('sha256');
  for (const rel of [...new Set(files)].sort()) {
    const file = Bun.file(join(root, rel));
    if (!(await file.exists())) continue;
    const bytes = await file.arrayBuffer();
    hash.update(JSON.stringify([rel, bytes.byteLength]));
    hash.update(bytes);
  }
  return hash.digest('hex');
}

/** The digest of each file of a private copy: `files`, and whatever else a walk finds there. */
export async function fileDigests(root: string, files: string[]): Promise<Map<string, string>> {
  const digests = new Map<string, string>();
  for (const rel of new Set([...files, ...(await listFiles(root))])) {
    const file = Bun.file(join(root, rel));
    if (!(await file.exists())) continue;
    digests.set(rel, new Bun.CryptoHasher('sha256').update(await file.arrayBuffer()).digest('hex'));
  }
  return digests;
}

/** The files that `now` has otherwise than `before`: changed, new or gone. */
export function changedFiles(before: Map<string, string>, now: Map<string, string>): string[] {
  return [...new Set([...before.keys(), ...now.keys()])]
    .filter((rel) => before.get(rel) !== now.get(rel))
    .sort();
}

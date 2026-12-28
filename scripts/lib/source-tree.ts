/**
 * The files of a checkout as the guards read them: listed once and read once a run, not once for
 * each of the forty that look at the same two thousand sources.
 *
 * FROM THE FILESYSTEM, never from git: a file that was just written is not in the index, and a
 * guard has to see it. Left out is what no guard is about: names that begin with a dot, links, and
 * what was built or fetched into the checkout.
 */
import { readdirSync, readFileSync } from 'node:fs';
import { Glob } from 'bun';

import { REPO_ROOT } from './git.ts';

/** Directories of the checkout's root that hold output. */
const OUTPUT = new Set(['build', 'tmp']);

export class SourceTree {
  private listed: string[] | undefined;
  private readonly matched = new Map<string, readonly string[]>();
  private readonly texts = new Map<string, string>();

  constructor(readonly root: string) {}

  /** Every file that one of `patterns` matches, once and in order. */
  files(...patterns: string[]): readonly string[] {
    const key = patterns.join('\0');
    let files = this.matched.get(key);
    if (files === undefined) {
      const globs = patterns.map((pattern) => new Glob(pattern));
      files = this.all().filter((file) => globs.some((glob) => glob.match(file)));
      this.matched.set(key, files);
    }
    return files;
  }

  /** The text of `file`, a path in the checkout. */
  text(file: string): string {
    let text = this.texts.get(file);
    if (text === undefined) {
      text = readFileSync(`${this.root}/${file}`, 'utf8');
      this.texts.set(file, text);
    }
    return text;
  }

  /** The same as lines, CRLF or not. */
  lines(file: string): string[] {
    return this.text(file).split(/\r?\n/);
  }

  private all(): string[] {
    if (this.listed !== undefined) return this.listed;
    const files: string[] = [];
    const walk = (dir: string) => {
      for (const entry of readdirSync(`${this.root}/${dir}`, { withFileTypes: true })) {
        const { name } = entry;
        if (name.startsWith('.') || name === 'node_modules') continue;
        if (entry.isFile()) files.push(`${dir}${name}`);
        else if (entry.isDirectory() && !(dir === '' && OUTPUT.has(name))) walk(`${dir}${name}/`);
      }
    };
    walk('');
    this.listed = files.sort();
    return this.listed;
  }
}

let checkout: SourceTree | undefined;

/** This checkout is read once a process; a fixture, which its test writes to, each time it is asked for. */
export function sourceTree(root: string): SourceTree {
  if (root !== REPO_ROOT) return new SourceTree(root);
  checkout ??= new SourceTree(root);
  return checkout;
}

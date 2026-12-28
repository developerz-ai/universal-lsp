/**
 * The files of a checkout as the guards read them: listed once and read once a run, not once for
 * each of the forty that look at the same two thousand sources.
 *
 * FROM THE FILESYSTEM, never from git: a file that was just written is not in the index, and a
 * guard has to see it. Left out is what no guard is about: names that begin with a dot, links, and
 * what was built or fetched into the checkout. A directory is read when a pattern leads into it, so
 * one that cannot be read stops the guards that are about it and no other.
 */
import { readdirSync, readFileSync } from 'node:fs';
import { Glob } from 'bun';

import { REPO_ROOT } from './git.ts';

/** Directories of the checkout's root that hold output. */
const OUTPUT = new Set(['build', 'tmp']);

interface Entry {
  name: string;
  directory: boolean;
}

/** `pattern` once for each combination of what its braces list. */
function spelledOut(pattern: string): string[] {
  const group = /\{([^{}]*)\}/.exec(pattern);
  if (group === null) return [pattern];
  const [braces, list = ''] = group;
  const behind = pattern.slice(group.index + braces.length);
  return list
    .split(',')
    .flatMap((one) => spelledOut(`${pattern.slice(0, group.index)}${one}${behind}`));
}

export class SourceTree {
  private readonly listed = new Map<string, Entry[]>();
  private readonly matched = new Map<string, readonly string[]>();
  private readonly texts = new Map<string, string>();

  constructor(readonly root: string) {}

  /** Every file that one of `patterns` matches, once and in order. */
  files(...patterns: string[]): readonly string[] {
    const key = patterns.join('\0');
    let files = this.matched.get(key);
    if (files === undefined) {
      files = this.find(patterns);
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

  private find(patterns: string[]): string[] {
    const globs = patterns.map((pattern) => new Glob(pattern));
    const found: string[] = [];
    /** `ways`: what each pattern still asks for from `dir` on, a name each; `**` is any number. */
    const walk = (dir: string, ways: string[][]) => {
      for (const { name, directory } of this.entries(dir)) {
        const path = `${dir}${name}`;
        if (!directory) {
          if (globs.some((glob) => glob.match(path))) found.push(path);
          continue;
        }
        const on = ways.flatMap((way) => {
          const [step = '', ...rest] = way;
          if (step === '**') return [way];
          return new Glob(step).match(name) ? [rest] : [];
        });
        if (on.length > 0) walk(`${path}/`, on);
      }
    };
    walk(
      '',
      patterns.flatMap(spelledOut).map((one) => one.split('/')),
    );
    return found.sort();
  }

  /** What is in `dir`, `''` or a path that ends in `/`. */
  private entries(dir: string): Entry[] {
    let entries = this.listed.get(dir);
    if (entries === undefined) {
      entries = readdirSync(`${this.root}/${dir}`, { withFileTypes: true })
        .filter((entry) => entry.isFile() || entry.isDirectory())
        .map((entry) => ({ name: entry.name, directory: entry.isDirectory() }))
        .filter(
          ({ name, directory }) =>
            !name.startsWith('.') &&
            name !== 'node_modules' &&
            !(directory && dir === '' && OUTPUT.has(name)),
        );
      this.listed.set(dir, entries);
    }
    return entries;
  }
}

let checkout: SourceTree | undefined;

/** This checkout is read once a process; a fixture, which its test writes to, each time it is asked for. */
export function sourceTree(root: string): SourceTree {
  if (root !== REPO_ROOT) return new SourceTree(root);
  checkout ??= new SourceTree(root);
  return checkout;
}

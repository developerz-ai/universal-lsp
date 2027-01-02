/**
 * A throwaway copy of a project, in which a rename is applied for real: what was written there, seen
 * from outside and not from what ulsp says, and how all of it is taken back (`bin/qa sweep`).
 */
import {
  constants,
  copyFileSync,
  lstatSync,
  mkdirSync,
  readdirSync,
  readFileSync,
  rmSync,
} from 'node:fs';
import { dirname, join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { QaError } from './lib/stats.ts';

/**
 * Each file with what changes when it is written or replaced. Not by git: it takes a file whose line
 * ends .gitattributes would change for one that somebody edited.
 */
function stamps(root: string): Map<string, string> {
  const out = new Map<string, string>();
  const walk = (dir: string) => {
    for (const entry of readdirSync(join(root, dir), { withFileTypes: true })) {
      const path = dir === '' ? entry.name : `${dir}/${entry.name}`;
      if (entry.isDirectory()) {
        if (entry.name !== '.git') walk(path);
      } else if (entry.isFile()) {
        const { ino, size, ctimeMs } = lstatSync(join(root, path));
        out.set(path, `${ino} ${size} ${ctimeMs}`);
      }
    }
  };
  walk('');
  return out;
}

export interface Written {
  /** The files that are other than they were, new or gone. */
  files: string[];
  /** `path:line` of each line that is another one now, with its text. */
  lines: Map<string, string>;
  /** What no rename does: a file that came or went, or has another number of lines. */
  otherwise: string[];
}

/** The lines that differ, by their number; undefined where there are more or fewer of them. */
export function changedLines(before: string, after: string): [number, string][] | undefined {
  const [was, is] = [before.split('\n'), after.split('\n')];
  if (was.length !== is.length) return undefined;
  return is.flatMap((text, i): [number, string][] =>
    text === was[i] ? [] : [[i + 1, text.trim()]],
  );
}

export class ProjectCopy {
  private known: Map<string, string>;

  private constructor(
    private readonly source: string,
    readonly root: string,
  ) {
    this.known = stamps(root);
  }

  /** All of `source`, its .git too, for ulsp asks that what is ignored. `root` must not be there. */
  static async of(source: string, root: string): Promise<ProjectCopy> {
    const cheap = process.platform === 'linux' ? ['--reflink=auto'] : [];
    const done = await run(['cp', '-a', ...cheap, source, root]);
    if (done.code !== 0) throw new QaError(`cp -a ${source} ${root}: ${done.stderr.trim()}`);
    return new ProjectCopy(source, root);
  }

  /** What was written since the copy was made or last put back. */
  written(): Written {
    const now = stamps(this.root);
    const files = [...new Set([...this.known.keys(), ...now.keys()])]
      .filter((path) => this.known.get(path) !== now.get(path))
      .sort();
    const out: Written = { files, lines: new Map(), otherwise: [] };
    for (const path of files) {
      if (!now.has(path) || !this.known.has(path)) {
        out.otherwise.push(`${path} ${now.has(path) ? 'is new' : 'is gone'}`);
        continue;
      }
      const [before, after] = [this.source, this.root].map((root) =>
        readFileSync(join(root, path), 'utf8'),
      ) as [string, string];
      const changed = changedLines(before, after);
      if (changed === undefined) out.otherwise.push(`${path} has another number of lines`);
      for (const [line, text] of changed ?? []) out.lines.set(`${path}:${line}`, text);
    }
    return out;
  }

  /** Puts `files` back as they are in the project. */
  restore(files: readonly string[]): void {
    for (const path of files) {
      const there = join(this.root, path);
      if (!this.known.has(path)) rmSync(there, { force: true });
      else {
        mkdirSync(dirname(there), { recursive: true });
        copyFileSync(join(this.source, path), there, constants.COPYFILE_FICLONE);
      }
    }
    if (files.length > 0) this.known = stamps(this.root);
  }
}

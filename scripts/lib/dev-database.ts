/**
 * The dev build's compile database, for what reads sources and builds nothing (bin/dev parse,
 * bin/dev tidy --files). A worktree that never built borrows the newest one of another checkout
 * of this repository: its flags are ours but for where the sources are. What that build
 * generated stays where it is.
 */
import { readdirSync, statSync } from 'node:fs';

import { argvOf, type CompileCommand } from './compile-commands.ts';
import { mainCheckout } from './git.ts';

export const DEV_DATABASE = 'build/dev/compile_commands.json';

export class DevDatabaseError extends Error {}

export interface DevDatabase {
  commands: CompileCommand[];
  /** The checkout whose build wrote it. */
  from: string;
}

/** `text` with each path of the checkout `from` as one of `root`, but for those of its build trees. */
export const movedPaths = (text: string, from: string, root: string): string =>
  text.replaceAll(from, (path, at: number) =>
    /^(?![\w.-]|\/build\/)/.test(text.slice(at + path.length)) ? root : path,
  );

const writtenAt = (checkout: string) =>
  statSync(`${checkout}/${DEV_DATABASE}`, { throwIfNoEntry: false })?.mtimeMs ?? 0;

export async function devDatabase(root: string): Promise<DevDatabase> {
  const main = mainCheckout(root);
  const worktrees = `${main}/.claude/worktrees`;
  const others = statSync(worktrees, { throwIfNoEntry: false }) ? readdirSync(worktrees) : [];
  const from = [root, main, ...others.map((name) => `${worktrees}/${name}`)]
    .filter((checkout) => writtenAt(checkout) > 0)
    .sort((a, b) => Number(b === root) - Number(a === root) || writtenAt(b) - writtenAt(a))[0];
  if (from === undefined)
    throw new DevDatabaseError(
      `no checkout of this repository has a ${DEV_DATABASE}, so nothing says how to read a ` +
        'source. Fix: cmake --preset dev && cmake --build build/dev --target ulsp_generated',
    );
  const commands = (await Bun.file(`${from}/${DEV_DATABASE}`).json()) as CompileCommand[];
  if (from === root) return { commands, from };
  const moved = commands.map(({ command: _, ...entry }, i) => ({
    ...entry,
    file: movedPaths(entry.file, from, root),
    arguments: argvOf(commands[i] as CompileCommand).map((word) => movedPaths(word, from, root)),
  }));
  return { commands: moved, from };
}

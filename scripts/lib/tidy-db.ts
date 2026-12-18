/**
 * The compile database clang-tidy reads: the dev tree's, with every precompiled header named
 * by a copy of its text. CMake force-includes `<target>.dir/cmake_pch.hxx`, and the compiler
 * that built the tree leaves its compiled form beside it. clang reads a compiled header only
 * of its own making: GCC's, in a dev tree GCC built, is refused, and the tree's
 * `-Werror -Winvalid-pch` makes that an error in every file whose flags come from such a
 * target, headers included (they borrow a stand-in's). The copy has nothing beside it, so
 * clang parses the text, as in CI, whose tidy tree compiles no header at all. A Clang tree
 * names its compiled header outright (`-Xclang -include-pch -Xclang <file>.pch`): that goes,
 * and the text include stays. Each command is rewritten as an argv, never as text: CMake
 * quotes a path with a space in it.
 */
import { copyFileSync, existsSync, mkdirSync } from 'node:fs';
import { dirname } from 'node:path';

import { argvOf, type CompileCommand } from './compile-commands.ts';

export class TidyDbError extends Error {}

/** The header CMake force-includes for a target's precompiled header. */
const isPchHeader = (arg: string) => arg.endsWith('/cmake_pch.hxx');

/** `database` with each precompiled header renamed to a copy under `dir`, and the copies. */
export function pchFree(
  database: readonly CompileCommand[],
  dir: string,
): { database: CompileCommand[]; copies: Array<[from: string, to: string]> } {
  const copies = new Map<string, string>();
  const copyOf = (header: string) => {
    if (!copies.has(header)) copies.set(header, `${dir}/pch/${copies.size}/cmake_pch.hxx`);
    return copies.get(header) as string;
  };
  const rewrite = (argv: readonly string[]): string[] => {
    const out: string[] = [];
    for (let i = 0; i < argv.length; i++) {
      const arg = argv[i] as string;
      if (arg === '-Xclang' && argv[i + 1] === '-include-pch' && argv[i + 2] === '-Xclang') {
        i += 3; // -Xclang -include-pch -Xclang <file>
        continue;
      }
      if (arg === '-include-pch') {
        i += 1;
        continue;
      }
      out.push(isPchHeader(arg) ? copyOf(arg) : arg);
    }
    return out;
  };
  return {
    database: database.map((entry) => {
      const { command: _command, arguments: _arguments, ...rest } = entry;
      return { ...rest, arguments: rewrite(argvOf(entry)) };
    }),
    copies: [...copies],
  };
}

/** Writes `<dir>/compile_commands.json` from `<tree>/compile_commands.json`, copies included. */
export async function writePchFreeDatabase(tree: string, dir: string): Promise<void> {
  const source = `${tree}/compile_commands.json`;
  const { database, copies } = pchFree((await Bun.file(source).json()) as CompileCommand[], dir);
  for (const [from, to] of copies) {
    if (!existsSync(from))
      throw new TidyDbError(
        `${from} is missing, though ${source} force-includes it. Fix: cmake --preset dev`,
      );
    mkdirSync(dirname(to), { recursive: true });
    copyFileSync(from, to);
  }
  await Bun.write(`${dir}/compile_commands.json`, JSON.stringify(database, null, 1));
}

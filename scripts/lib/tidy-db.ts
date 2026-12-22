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
 *
 * EVERY HEADER GETS AN ENTRY. Without one clang-tidy borrows the flags of whichever file in the
 * whole database looks most like it, so the cached verdict had to key on the whole database: a
 * change that added one test linted all 385 headers again, a quarter of a full run. Here the
 * choice is ours (`standIn`), and the header keys on the flags it was linted with. The few
 * sources this tree does not build (another OS's, graph-lite's standalone test) still borrow.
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

/** `engine/include/engine/mcp/tools/map.hpp` -> [`mcp`, `tools`]: where a file sits in its subsystem. */
function moduleOf(path: string): string[] {
  const [subsystem, ...dirs] = path.split('/').slice(0, -1);
  return dirs.filter((dir) => dir !== 'src' && dir !== 'include' && dir !== subsystem);
}

const stem = (path: string) => path.slice(path.lastIndexOf('/') + 1).replace(/\.\w+$/, '');

/**
 * The source whose flags lint the header `file`, of the repo-relative `sources`: of its
 * subsystem, in the module nearest to its own, one with its name when there is one, else the
 * first by name.
 */
export function standIn(file: string, sources: readonly string[]): string | undefined {
  const wanted = moduleOf(file);
  const near = (source: string) => {
    const module = moduleOf(source);
    const apart = wanted.findIndex((dir, i) => module[i] !== dir);
    const shared = apart === -1 ? wanted.length : apart;
    // Of two that share as much, the one that goes less far elsewhere.
    return shared * 1000 - (module.length - shared) * 10 + (stem(source) === stem(file) ? 1 : 0);
  };
  const [subsystem] = file.split('/');
  return sources
    .filter((source) => source.split('/')[0] === subsystem)
    .toSorted((a, b) => near(b) - near(a) || (a < b ? -1 : 1))[0];
}

/** Flags that name what a compile makes: its stand-in's, not the file's. */
const OUTPUT_FLAGS = ['-o', '-MF', '-MT', '-MQ'];

/** An entry, with its stand-in's flags, for each header among `files` (repo-relative). */
export function headerEntries(
  database: readonly CompileCommand[],
  root: string,
  files: readonly string[],
): CompileCommand[] {
  const known = new Map(
    database
      .filter(({ file }) => file.startsWith(`${root}/`))
      .map((entry) => [entry.file.slice(root.length + 1), entry]),
  );
  const sources = [...known.keys()].filter((source) => source.endsWith('.cpp'));
  return files
    .filter((path) => /\.(?:h|hpp)$/.test(path))
    .map((path) => {
      const source = standIn(path, sources);
      if (source === undefined)
        throw new TidyDbError(
          `${path}: the compile database has no source of its subsystem, so nothing says how to ` +
            'read it. Fix: cmake --preset dev, or teach standIn in scripts/lib/tidy-db.ts',
        );
      const entry = known.get(source) as CompileCommand;
      const flags = argvOf(entry).filter(
        (arg, i, argv) =>
          !OUTPUT_FLAGS.includes(arg) &&
          !OUTPUT_FLAGS.includes(argv[i - 1] ?? '') &&
          !['-c', '-MD', entry.file].includes(arg),
      );
      const file = `${root}/${path}`;
      return { directory: entry.directory, file, arguments: [...flags, '-x', 'c++-header', file] };
    });
}

/**
 * Writes `<dir>/compile_commands.json` from `<tree>/compile_commands.json`: copies included, and
 * an entry for each header among `files`, the repo-relative paths under `root` that are linted.
 */
export async function writeTidyDatabase(
  tree: string,
  dir: string,
  root: string,
  files: readonly string[],
): Promise<void> {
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
  const entries = [...database, ...headerEntries(database, root, files)];
  await Bun.write(`${dir}/compile_commands.json`, JSON.stringify(entries, null, 1));
}

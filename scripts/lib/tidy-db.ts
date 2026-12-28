/**
 * The compile database clang-tidy reads: the dev tree's, without its precompiled headers.
 * CMake force-includes `<target>.dir/cmake_pch.hxx`. clang reads a compiled header only of
 * its own making: the one GCC left beside it is refused, and `-Werror -Winvalid-pch` makes
 * that an error in every file. Its text would hide an include the file forgot and make each
 * file parse what the busiest ones need. So the include goes, and each file is read as the
 * release build compiles it. A Clang tree names its compiled header outright (`-Xclang
 * -include-pch -Xclang <file>.pch`): that goes too. Each command is rewritten as an argv,
 * never as text: CMake quotes a path with a space in it.
 *
 * EVERY LINTED FILE HAS AN ENTRY, headers and the few sources this tree does not build (another
 * OS's, graph-lite's standalone test) too. Without one clang-tidy borrows the flags of whichever
 * file in the whole database looks most like it. So a new entry elsewhere could take a file's
 * include path away, and the cached verdict had to key on the whole database: a change that
 * added one test linted all 385 headers again, a quarter of a full run. Here the choice is ours
 * (`standIn`), and the file keys on the flags it was linted with.
 */
import { resolve } from 'node:path';

import { argvOf, type CompileCommand } from './compile-commands.ts';

export class TidyDbError extends Error {}

/** The header CMake force-includes for a target's precompiled header. */
const isPchHeader = (arg: string | undefined) => arg?.endsWith('/cmake_pch.hxx') === true;

/** `argv` without the precompiled header, in GCC's spelling and in both of clang's. */
export function pchFree(argv: readonly string[]): string[] {
  const out: string[] = [];
  for (let i = 0; i < argv.length; i++) {
    // Through the driver each word has an -Xclang of its own: -Xclang -include -Xclang <file>.
    const step = argv[i] === '-Xclang' ? 2 : 1;
    const flag = argv[i + step - 1];
    if (flag === '-include-pch' || (flag === '-include' && isPchHeader(argv[i + 2 * step - 1]))) {
      i += 2 * step - 1;
      continue;
    }
    out.push(argv[i] as string);
  }
  return out;
}

/** What of a debugger's a compile writes: no check reads it, and a verdict is keyed on the flags. */
const DEBUG_INFO = /^-g(?:[0-3]|z=.*|split-dwarf|line-tables-only|dwarf.*)?$/;

/** `engine/include/engine/mcp/tools/map.hpp` -> [`mcp`, `tools`]: where a file sits in its subsystem. */
function moduleOf(path: string): string[] {
  const [subsystem, ...dirs] = path.split('/').slice(0, -1);
  return dirs.filter((dir) => dir !== 'src' && dir !== 'include' && dir !== subsystem);
}

const stem = (path: string) => path.slice(path.lastIndexOf('/') + 1).replace(/\.\w+$/, '');

/**
 * The source whose flags lint `file`, which has none, of the repo-relative `sources`: of its
 * subsystem, in the module nearest to its own, one with its name when there is one, else one
 * whose name goes on from it (`verbs_bench.cpp` for `verbs.hpp`: files of one directory can be
 * of two targets, and only one of them sees what the header includes), else one that begins with
 * its first word (`doctor_entries.cpp` for `doctor_rows.hpp`), else the first by name. A file of
 * no subsystem that is built (a scratch file nobody added yet) takes some source's: with none it
 * would stop the lint of every other file.
 */
export function standIn(file: string, sources: readonly string[]): string | undefined {
  const wanted = moduleOf(file);
  const name = stem(file);
  const near = (source: string) => {
    const module = moduleOf(source);
    const apart = wanted.findIndex((dir, i) => module[i] !== dir);
    const shared = apart === -1 ? wanted.length : apart;
    // Of two that share as much, the one that goes less far elsewhere.
    const other = stem(source);
    const kin =
      other === name
        ? 3
        : other.startsWith(`${name}_`)
          ? 2
          : other.split('_')[0] === name.split('_')[0]
            ? 1
            : 0;
    return shared * 1000 - (module.length - shared) * 10 + kin;
  };
  const [subsystem] = file.split('/');
  const own = sources.filter((source) => source.split('/')[0] === subsystem);
  return (own.length > 0 ? own : sources).toSorted(
    (a, b) => near(b) - near(a) || (a < b ? -1 : 1),
  )[0];
}

/** Flags that name what a compile makes: its stand-in's, not the file's. */
const OUTPUT_FLAGS = ['-o', '-MF', '-MT', '-MQ'];

/** What of `entry` says how a file is read: not its source, nor what the compile makes. */
export const readingFlags = (entry: CompileCommand): string[] =>
  argvOf(entry).filter(
    (arg, i, argv) =>
      !OUTPUT_FLAGS.includes(arg) &&
      !OUTPUT_FLAGS.includes(argv[i - 1] ?? '') &&
      !['-c', '-MD'].includes(arg) &&
      // The source, which a command may name from its own directory.
      (arg.startsWith('-') || resolve(entry.directory, arg) !== entry.file),
  );

/** An entry, with its stand-in's flags, for each of `files` (repo-relative) that has none. */
export function missingEntries(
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
    .filter((path) => !known.has(path))
    .map((path) => {
      const source = standIn(path, sources);
      if (source === undefined)
        throw new TidyDbError(
          `${path}: the compile database has no source of this tree, so nothing says how to ` +
            'read it. Fix: cmake --preset dev',
        );
      const entry = known.get(source) as CompileCommand;
      const flags = readingFlags(entry);
      const file = `${root}/${path}`;
      const language = /\.(?:h|hpp)$/.test(path) ? ['-x', 'c++-header'] : [];
      return { directory: entry.directory, file, arguments: [...flags, ...language, file] };
    });
}

/**
 * Writes `<dir>/compile_commands.json` from the build's `commands`, with an entry for each of
 * `files` that has none: the repo-relative paths under `root` that are linted.
 */
export async function writeTidyDatabase(
  commands: readonly CompileCommand[],
  dir: string,
  root: string,
  files: readonly string[],
): Promise<void> {
  const database = commands.map((entry) => {
    const { command: _command, arguments: _arguments, ...rest } = entry;
    return { ...rest, arguments: pchFree(argvOf(entry)).filter((arg) => !DEBUG_INFO.test(arg)) };
  });
  const entries = [...database, ...missingEntries(database, root, files)];
  await Bun.write(`${dir}/compile_commands.json`, JSON.stringify(entries, null, 1));
}

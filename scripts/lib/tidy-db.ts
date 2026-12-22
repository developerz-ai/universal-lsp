/**
 * The compile database clang-tidy reads: the dev tree's, without its precompiled headers.
 * CMake force-includes `<target>.dir/cmake_pch.hxx`. clang reads a compiled header only of
 * its own making: the one GCC left beside it is refused, and `-Werror -Winvalid-pch` makes
 * that an error in every file. Its text would hide an include the file forgot and make each
 * file parse what the busiest ones need. So the include goes, and each file is read as the
 * release build compiles it. A Clang tree names its compiled header outright (`-Xclang
 * -include-pch -Xclang <file>.pch`): that goes too. Each command is rewritten as an argv,
 * never as text: CMake quotes a path with a space in it.
 */
import { argvOf, type CompileCommand } from './compile-commands.ts';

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

/** Writes `<dir>/compile_commands.json` from `<tree>/compile_commands.json`. */
export async function writePchFreeDatabase(tree: string, dir: string): Promise<void> {
  const source = (await Bun.file(`${tree}/compile_commands.json`).json()) as CompileCommand[];
  const database = source.map((entry) => {
    const { command: _command, arguments: _arguments, ...rest } = entry;
    return { ...rest, arguments: pchFree(argvOf(entry)) };
  });
  await Bun.write(`${dir}/compile_commands.json`, JSON.stringify(database, null, 1));
}
